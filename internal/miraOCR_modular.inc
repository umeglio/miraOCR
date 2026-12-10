#include "miraOCR.hpp"
#include "internal/linear_native.hpp"
#include "internal/linear_photo.hpp"
#include "internal/qr_negative_bound.hpp"
#include "internal/qr_detect.hpp"
#include "internal/qr_decode.hpp"
#include "internal/frame_prediction.hpp"
#include "internal/parallel_decoder.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <unordered_set>

namespace miraOCR {
namespace {

constexpr int kLeftL[10][4] = {
    {3,2,1,1}, {2,2,2,1}, {2,1,2,2}, {1,4,1,1}, {1,1,3,2},
    {1,2,3,1}, {1,1,1,4}, {1,3,1,2}, {1,2,1,3}, {3,1,1,2}
};
constexpr int kLeftG[10][4] = {
    {1,1,2,3}, {1,2,2,2}, {2,2,1,2}, {1,1,4,1}, {2,3,1,1},
    {1,3,2,1}, {4,1,1,1}, {2,1,3,1}, {3,1,2,1}, {2,1,1,3}
};
constexpr const char* kParity[10] = {
    "LLLLLL", "LLGLGG", "LLGGLG", "LLGGGL", "LGLLGG",
    "LGGLLG", "LGGGLL", "LGLGLG", "LGLGGL", "LGGLGL"
};

double clamp01(double n) { return std::clamp(n, 0.0, 1.0); }

int bytes_per_pixel(PixelFormat format) {
    switch (format) {
    case PixelFormat::Gray8: return 1;
    case PixelFormat::RGB24: return 3;
    case PixelFormat::RGBA32: return 4;
    }
    throw std::invalid_argument("pixel format non valido");
}

int checked_stride(const Frame& frame) {
    if (!frame.data || frame.width <= 0 || frame.height <= 0 ||
        frame.width > 65535 || frame.height > 65535 ||
        static_cast<std::uint64_t>(frame.width) * frame.height > 64u * 1024u * 1024u)
        throw std::invalid_argument("frame nullo o dimensioni non valide");
    const int bpp = bytes_per_pixel(frame.format);
    if (frame.width > std::numeric_limits<int>::max() / bpp)
        throw std::invalid_argument("frame troppo largo");
    const int row = frame.width * bpp;
    const int stride = frame.stride == 0 ? row : frame.stride;
    if (stride < row) throw std::invalid_argument("stride inferiore alla larghezza della riga");
    return stride;
}

std::string normalize_name(std::string s) {
    std::string out;
    for (unsigned char c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<unsigned char>(c - 'A' + 'a');
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) out.push_back(static_cast<char>(c));
    }
    return out;
}

bool permits_native_format(const ScanOptions& options, const std::string& format) {
    if (options.formats.empty()) return true;
    const std::string wanted = normalize_name(format);
    for (const auto& f : options.formats)
        if (normalize_name(f) == wanted || normalize_name(f) == "eanupc") return true;
    return false;
}

std::vector<std::uint8_t> as_gray(const Frame& frame, int stride) {
    std::vector<std::uint8_t> gray(static_cast<size_t>(frame.width) * frame.height);
    for (int y = 0; y < frame.height; ++y) {
        const auto* src = frame.data + static_cast<size_t>(y) * stride;
        auto* dst = gray.data() + static_cast<size_t>(y) * frame.width;
        if (frame.format == PixelFormat::Gray8) {
            std::memcpy(dst, src, static_cast<size_t>(frame.width));
        } else {
            const int bpp = bytes_per_pixel(frame.format);
            for (int x = 0; x < frame.width; ++x) {
                const auto* p = src + static_cast<size_t>(x) * bpp;
                dst[x] = static_cast<std::uint8_t>((306 * p[0] + 601 * p[1] + 117 * p[2] + 512) >> 10);
            }
        }
    }
    return gray;
}

// Il seguente decoder EAN e la stabilizzazione piu' sotto sono estratti e resi
// indipendenti da rest_VISION_SCAN.cpp. Legge EAN-13 e UPC-A su righe gray8.
double relative_error(const double* observed, const int* expected, int count) {
    double error = 0, weight = 0;
    for (int i = 0; i < count; ++i) {
        error += std::abs(observed[i] - expected[i]);
        weight += expected[i];
    }
    return weight ? error / weight : 999.0;
}

bool match_digit(const int* runs, const int patterns[10][4], int& digit, double& error) {
    const int total = runs[0] + runs[1] + runs[2] + runs[3];
    if (total <= 0) return false;
    double scaled[4];
    for (int i = 0; i < 4; ++i) scaled[i] = runs[i] * 7.0 / total;
    digit = -1; error = 999.0;
    for (int i = 0; i < 10; ++i) {
        const double current = relative_error(scaled, patterns[i], 4);
        if (current < error) { error = current; digit = i; }
    }
    return digit >= 0;
}

char ean_check_digit(const char* digits12) {
    int sum = 0;
    for (int i = 0; i < 12; ++i) sum += (digits12[i] - '0') * (i % 2 ? 3 : 1);
    return static_cast<char>('0' + (10 - sum % 10) % 10);
}

bool decode_ean_window(const std::vector<int>& runs, const std::vector<std::uint8_t>& colors,
                       const std::vector<int>& starts, size_t offset, int y,
                       int width, int height, Code& out) {
    if (offset + 59 > runs.size() || colors[offset] != 1) return false;
    int total_width = 0;
    for (size_t i = offset; i < offset + 59; ++i) total_width += runs[i];
    if (total_width <= 40) return false;
    const double module = total_width / 95.0;
    const int guard1[3] = {1,1,1}, guard2[5] = {1,1,1,1,1};
    const double start[3] = {runs[offset] / module, runs[offset+1] / module, runs[offset+2] / module};
    const double middle[5] = {runs[offset+27] / module, runs[offset+28] / module, runs[offset+29] / module,
                              runs[offset+30] / module, runs[offset+31] / module};
    const double end[3] = {runs[offset+56] / module, runs[offset+57] / module, runs[offset+58] / module};
    const double guard_error = std::max({relative_error(start, guard1, 3),
                                         relative_error(middle, guard2, 5), relative_error(end, guard1, 3)});
    if (guard_error > 0.42) return false;
    char parity[7] = {}, digits[14] = {};
    double total_error = guard_error;
    for (int i = 0; i < 6; ++i) {
        const int* group = &runs[offset + 3 + static_cast<size_t>(i * 4)];
        int l = -1, g = -1; double el = 999, eg = 999;
        if (!match_digit(group, kLeftL, l, el) || !match_digit(group, kLeftG, g, eg)) return false;
        if (std::min(el, eg) > 0.40) return false;
        const bool use_g = eg < el;
        digits[i+1] = static_cast<char>('0' + (use_g ? g : l));
        parity[i] = use_g ? 'G' : 'L';
        total_error += std::min(el, eg);
    }
    int first = -1;
    for (int i = 0; i < 10; ++i) if (std::strncmp(parity, kParity[i], 6) == 0) { first = i; break; }
    if (first < 0) return false;
    digits[0] = static_cast<char>('0' + first);
    for (int i = 0; i < 6; ++i) {
        const int* group = &runs[offset + 32 + static_cast<size_t>(i * 4)];
        int digit = -1; double error = 999;
        if (!match_digit(group, kLeftL, digit, error) || error > 0.40) return false;
        digits[i+7] = static_cast<char>('0' + digit);
        total_error += error;
    }
    if (ean_check_digit(digits) != digits[12]) return false;
    const bool upc = digits[0] == '0';
    out.format = upc ? "upc_a" : "ean_13";
    out.text.assign(digits + (upc ? 1 : 0), digits + 13);
    const int x0 = starts[offset], x1 = starts[offset+58] + runs[offset+58];
    const int box_height = std::max(18, static_cast<int>(std::round(height * 0.24)));
    const double bx = clamp01(static_cast<double>(x0) / width);
    const double by = clamp01(static_cast<double>(std::max(0, y - box_height/2)) / height);
    out.box = {bx, by,
               std::min(1.0 - bx, clamp01(static_cast<double>(x1 - x0) / width)),
               std::min(1.0 - by, clamp01(static_cast<double>(box_height) / height))};
    out.confidence = std::min(0.999, std::max(0.0, 0.985 - std::min(0.72, total_error / 14.0 * 0.62)));
    return true;
}

std::vector<Code> scan_native_ean(const Frame& frame, int stride, const ScanOptions& options) {
    std::vector<Code> out;
    if (frame.width <= 32 || frame.height <= 16) return out;
    std::vector<std::uint8_t> converted;
    const std::uint8_t* gray = frame.data;
    int gray_stride = stride;
    if (frame.format != PixelFormat::Gray8) {
        converted = as_gray(frame, stride);
        gray = converted.data();
        gray_stride = frame.width;
    }
    std::unordered_set<std::string> seen;
    for (double ratio : {0.34, 0.50, 0.66}) {
        const int y = std::clamp(static_cast<int>(std::round(frame.height * ratio)), 0, frame.height-1);
        const auto* row = gray + static_cast<size_t>(y) * gray_stride;
        std::uint8_t min_v = 255, max_v = 0;
        for (int x = 0; x < frame.width; ++x) { min_v = std::min(min_v, row[x]); max_v = std::max(max_v, row[x]); }
        if (static_cast<int>(max_v) - min_v < 24) continue;
        const int threshold = min_v + (max_v - min_v) / 2;
        std::vector<std::uint8_t> bits(static_cast<size_t>(frame.width));
        for (int x = 0; x < frame.width; ++x) bits[x] = row[x] < threshold;
        std::vector<std::uint8_t> smooth = bits;
        for (int x = 1; x + 1 < frame.width; ++x)
            if (bits[x-1] == bits[x+1] && bits[x] != bits[x-1]) smooth[x] = bits[x-1];
        std::vector<int> runs, starts;
        std::vector<std::uint8_t> colors;
        std::uint8_t color = smooth[0]; int count = 1, start = 0;
        for (int x = 1; x < frame.width; ++x) {
            if (smooth[x] == color) { ++count; continue; }
            runs.push_back(count); starts.push_back(start); colors.push_back(color);
            color = smooth[x]; count = 1; start = x;
        }
        runs.push_back(count); starts.push_back(start); colors.push_back(color);
        for (size_t i = 0; i + 58 < runs.size(); ++i) {
            Code hit;
            if (!decode_ean_window(runs, colors, starts, i, y, frame.width, frame.height, hit)) continue;
            if (!permits_native_format(options, hit.format)) continue;
            if (!seen.insert(hit.format + "|" + hit.text).second) continue;
            out.push_back(std::move(hit));
            if (options.mode == Mode::Single || out.size() >= options.max_codes) return out;
        }
        if (!out.empty()) break;
    }
    return out;
}

std::unordered_set<std::string> requested_formats(const ScanOptions& options) {
    std::unordered_set<std::string> requested;
    for (const auto& name : options.formats) {
        std::string key = normalize_name(name);
        if (key == "qr") key = "qrcode";
        if (key == "eanupc") {
            requested.insert("ean13"); requested.insert("ean8");
            requested.insert("upca"); requested.insert("upce");
            continue;
        }
        if (key != "ean13" && key != "ean8" && key != "upca" && key != "upce" &&
            key != "code128" && key != "code39" && key != "qrcode")
            throw std::invalid_argument("formato non supportato: " + name);
        requested.insert(std::move(key));
    }
    return requested;
}

std::vector<Code> scan_multi(const Frame& frame, int stride, const ScanOptions& options,
                             const std::unordered_set<std::string>& requested) {
    const auto enabled = [&](const char* name) {
        return requested.empty() || requested.count(normalize_name(name)) != 0;
    };
    std::vector<std::uint8_t> converted;
    const std::uint8_t* gray = frame.data;
    int gray_stride = stride;
    if (frame.format != PixelFormat::Gray8) {
        converted = as_gray(frame, stride);
        gray = converted.data();
        gray_stride = frame.width;
    }
    const unsigned limit = options.mode == Mode::Single ? 1u : options.max_codes;
    std::vector<Code> out;
    const bool quick_multi_roi = options.mode == Mode::AugmentedReality &&
                                 frame.width <= 320 && frame.height <= 320;
    if ((options.mode == Mode::Single || quick_multi_roi) && enabled("qr_code") &&
        detail::quick_qr_hint(gray, frame.width, frame.height, gray_stride)) {
        const auto quick_candidates = detail::quick_qr_candidates(gray, frame.width,
                                                                   frame.height, gray_stride, 1);
        for (const auto& candidate : quick_candidates) {
            detail::QrPayload payload;
            if (!detail::decode_qr_modules(candidate.modules, candidate.side, payload) || payload.text.empty())
                continue;
            const double bx = clamp01(candidate.x / frame.width);
            const double by = clamp01(candidate.y / frame.height);
            Code code;
            code.format = "qr_code";
            code.text = std::move(payload.text);
            code.box = {bx, by,
                        std::min(1.0 - bx, clamp01(candidate.w / frame.width)),
                        std::min(1.0 - by, clamp01(candidate.h / frame.height))};
            code.confidence = 1.0;
            if (code.box.w > 0 && code.box.h > 0 &&
                (options.mode == Mode::Single ||
                 detail::quick_qr_covers_all_edges(gray, frame.width, frame.height,
                                                   gray_stride, candidate)))
                return {std::move(code)};
        }
    }
    const bool linear_enabled = enabled("ean_13") || enabled("ean_8") || enabled("upc_a") ||
                                enabled("upc_e") || enabled("code_128") || enabled("code_39");
    const bool qr_enabled = enabled("qr_code");
    const bool linear_possible = linear_enabled &&
        detail::may_have_linear_code(gray, frame.width, frame.height, gray_stride);
    const unsigned qr_budget = std::min(48u, std::max(12u, limit * 4u));
    const auto query_qr = [gray, width = frame.width, height = frame.height,
                           gray_stride, qr_budget, fast_single = options.mode == Mode::Single]() {
        return detail::find_qr_candidates_validated(
            gray, width, height, gray_stride, qr_budget,
            [](const detail::QrCandidate& candidate) {
                detail::QrPayload payload;
                return detail::decode_qr_modules(candidate.modules, candidate.side, payload) &&
                       !payload.text.empty();
            }, fast_single);
    };
    std::future<std::vector<detail::QrCandidate>> qr_future;
    const bool parallel_qr = options.mode == Mode::AugmentedReality && linear_possible &&
                             qr_enabled && static_cast<std::uint64_t>(frame.width) * frame.height >= 100000;
    if (parallel_qr) {
        static detail::ParallelDecoderPool qr_pool(1);
        qr_future = qr_pool.submit(query_qr);
    }
    try {
    if (linear_enabled) {
        const unsigned linear_budget = options.mode == Mode::Single && requested.empty()
            ? 1u : std::min(128u, std::max(32u, limit * 4u));
        std::vector<detail::LinearHit> hits;
        if (linear_possible)
            hits = detail::scan_linear(gray, frame.width, frame.height,
                                       gray_stride, linear_budget);
        hits.erase(std::remove_if(hits.begin(), hits.end(), [&](const detail::LinearHit& hit) {
            return !enabled(hit.format.c_str());
        }), hits.end());
        if (options.thorough_photo && hits.size() < limit &&
            (enabled("ean_13") || enabled("ean_8") || enabled("upc_a") || enabled("upc_e"))) {
            auto extra = detail::scan_linear_photo_extra(gray, frame.width, frame.height,
                                                          gray_stride, limit, hits);
            for (auto& hit : extra) hits.push_back(std::move(hit));
        }
        for (auto& hit : hits) {
            if (!enabled(hit.format.c_str())) continue;
            const double bx = clamp01(hit.x / frame.width);
            const double by = clamp01(hit.y / frame.height);
            Code code;
            code.format = std::move(hit.format);
            code.text = std::move(hit.text);
            code.box = {bx, by,
                        std::min(1.0 - bx, clamp01(hit.w / frame.width)),
                        std::min(1.0 - by, clamp01(hit.h / frame.height))};
            code.confidence = hit.confidence;
            if (!code.text.empty() && code.box.w > 0 && code.box.h > 0)
                out.push_back(std::move(code));
        }
        if (options.mode == Mode::Single && !out.empty()) {
            out.resize(1);
            return out;
        }
    }
    } catch (...) {
        if (qr_future.valid()) qr_future.wait(); // il job usa pixel del frame in prestito
        throw;
    }
    if (out.empty() && qr_enabled && !qr_future.valid()) {
        const auto edges = detail::summarize_until_strong_gray8(gray, frame.width,
                                                                 frame.height, gray_stride);
        if (edges.valid && edges.complete && !edges.has_strong_edge && edges.span() < 48)
            return out; // anche il detector QR completo tornerebbe vuoto
    }
    if (qr_enabled) {
        const auto candidates = qr_future.valid() ? qr_future.get() : query_qr();
        for (const auto& candidate : candidates) {
            detail::QrPayload payload;
            if (!detail::decode_qr_modules(candidate.modules, candidate.side, payload) || payload.text.empty())
                continue;
            const double bx = clamp01(candidate.x / frame.width);
            const double by = clamp01(candidate.y / frame.height);
            Code code;
            code.format = "qr_code";
            code.text = std::move(payload.text);
            code.box = {bx, by,
                        std::min(1.0 - bx, clamp01(candidate.w / frame.width)),
                        std::min(1.0 - by, clamp01(candidate.h / frame.height))};
            code.confidence = 1.0;
            bool duplicate = false;
            for (const auto& prior : out) {
                if (prior.format != code.format || prior.text != code.text) continue;
                const double ix = std::max(0.0, std::min(prior.box.x+prior.box.w,code.box.x+code.box.w) -
                                               std::max(prior.box.x,code.box.x));
                const double iy = std::max(0.0, std::min(prior.box.y+prior.box.h,code.box.y+code.box.h) -
                                               std::max(prior.box.y,code.box.y));
                const double uni = prior.box.w*prior.box.h + code.box.w*code.box.h - ix*iy;
                if (uni > 0 && ix*iy/uni > 0.65) { duplicate = true; break; }
            }
            if (!duplicate && code.box.w > 0 && code.box.h > 0)
                out.push_back(std::move(code));
        }
    }
    if (out.size() > limit) out.resize(limit);
    return out;
}

double overlap_score(const Code& stable, const Code& incoming) {
    if (stable.text != incoming.text || stable.format != incoming.format) return 0.0;
    const auto& a = stable.box; const auto& b = incoming.box;
    const double iw = std::max(0.0, std::min(a.x+a.w, b.x+b.w) - std::max(a.x,b.x));
    const double ih = std::max(0.0, std::min(a.y+a.h, b.y+b.h) - std::max(a.y,b.y));
    const double inter = iw * ih;
    const double uni = a.w*a.h + b.w*b.h - inter;
    const double iou = uni > 0 ? inter / uni : 0;
    const double dx = (a.x+a.w*0.5) - (b.x+b.w*0.5);
    const double dy = (a.y+a.h*0.5) - (b.y+b.h*0.5);
    const double center = 1.0 - std::min(1.0, std::sqrt(dx*dx+dy*dy)*2.0);
    return std::max(iou, center*0.75);
}

} // namespace

std::vector<Code> Scanner::scan(const Frame& frame, const ScanOptions& options) const {
    const int stride = checked_stride(frame);
    if (options.max_codes == 0) throw std::invalid_argument("max_codes deve essere > 0");
    if (options.engine == Engine::NativeEan) return scan_native_ean(frame, stride, options);
    if (options.engine != Engine::MultiFormat) throw std::invalid_argument("motore non valido");
    const auto requested = requested_formats(options);
    // Nel caso singolo che ammette EAN/UPC, il percorso originario termina
    // appena trova un simbolo valido; evita la ricerca completa QR/1D.
    if (options.mode == Mode::Single &&
        (requested.empty() || requested.count("ean13") || requested.count("upca")) &&
        (frame.format != PixelFormat::Gray8 ||
         detail::possible_ean_on_fast_rows(frame.data, frame.width, frame.height, stride))) {
        auto quick = scan_native_ean(frame, stride, options);
        if (!quick.empty()) return quick;
    }
    return scan_multi(frame, stride, options, requested);
}

Tracker::Tracker(unsigned stable_hits, std::int64_t ttl_ms)
    : stable_hits_(std::max(1u, stable_hits)), ttl_ms_(std::max<std::int64_t>(1, ttl_ms)) {}

std::vector<Code> Tracker::update(const std::vector<Code>& detections, std::int64_t timestamp_ms) {
    if (!tracks_.empty() && timestamp_ms < tracks_.front().last_seen_ms) tracks_.clear();
    tracks_.erase(std::remove_if(tracks_.begin(), tracks_.end(), [this, timestamp_ms](const Track& t) {
        return timestamp_ms - t.last_seen_ms > ttl_ms_;
    }), tracks_.end());
    std::vector<bool> used(tracks_.size(), false);
    for (const auto& detection : detections) {
        if (detection.format.empty() || detection.text.empty() || detection.box.w <= 0 || detection.box.h <= 0) continue;
        size_t best = tracks_.size(); double score = 0;
        for (size_t i = 0; i < tracks_.size(); ++i) {
            if (used[i]) continue;
            const double current = overlap_score(tracks_[i].code, detection);
            if (current > score) { score = current; best = i; }
        }
        if (best < tracks_.size() && score >= 0.32) {
            auto& target = tracks_[best];
            const double alpha = target.code.hits >= 4 ? 0.28 : 0.45;
            target.code.box.x = target.code.box.x*(1-alpha) + detection.box.x*alpha;
            target.code.box.y = target.code.box.y*(1-alpha) + detection.box.y*alpha;
            target.code.box.w = target.code.box.w*(1-alpha) + detection.box.w*alpha;
            target.code.box.h = target.code.box.h*(1-alpha) + detection.box.h*alpha;
            target.code.confidence = std::max(target.code.confidence*0.84, detection.confidence);
            ++target.code.hits;
            target.last_seen_ms = timestamp_ms;
            used[best] = true;
        } else if (tracks_.size() < 48) {
            Track fresh;
            fresh.code = detection;
            fresh.code.hits = 1;
            fresh.last_seen_ms = timestamp_ms;
            tracks_.push_back(std::move(fresh));
            used.push_back(true);
        }
    }
    std::vector<Code> out;
    out.reserve(tracks_.size());
    for (const auto& t : tracks_) {
        Code code = t.code;
        code.stable = code.hits >= stable_hits_;
        out.push_back(std::move(code));
    }
    return out;
}

void Tracker::reset() { tracks_.clear(); }

ArSession::ArSession(unsigned stable_hits, std::int64_t ttl_ms)
    : tracker_(stable_hits, ttl_ms) {}

std::vector<Code> ArSession::process(const Frame& frame, std::int64_t timestamp_ms, ScanOptions options) {
    options.mode = Mode::AugmentedReality;
    return tracker_.update(scanner_.scan(frame, options), timestamp_ms);
}

void ArSession::reset() { tracker_.reset(); }

PredictiveArSession::PredictiveArSession(unsigned stable_hits, std::int64_t ttl_ms,
                                         unsigned full_refresh_every)
    : tracker_(stable_hits, ttl_ms),
      predictor_(std::make_unique<detail::FramePredictor>(full_refresh_every)) {}

PredictiveArSession::~PredictiveArSession() = default;
PredictiveArSession::PredictiveArSession(PredictiveArSession&&) noexcept = default;
PredictiveArSession& PredictiveArSession::operator=(PredictiveArSession&&) noexcept = default;

PredictiveFrameResult PredictiveArSession::process(const Frame& frame,
                                                   std::int64_t timestamp_ms,
                                                   ScanOptions options) {
    const int stride = checked_stride(frame);
    if (options.max_codes == 0) throw std::invalid_argument("max_codes deve essere > 0");
    if (options.engine != Engine::MultiFormat && options.engine != Engine::NativeEan)
        throw std::invalid_argument("motore non valido");
    const auto parsed_formats = requested_formats(options);
    std::vector<std::string> normalized_formats(parsed_formats.begin(), parsed_formats.end());
    std::sort(normalized_formats.begin(), normalized_formats.end());
    if (has_options_ && (normalized_formats != last_formats_ ||
                         options.engine != last_engine_ || options.max_codes != last_max_codes_ ||
                         options.thorough_photo != last_thorough_photo_))
        reset(); // allargare/restringere il catalogo richiede un frame pieno
    last_formats_ = std::move(normalized_formats);
    last_engine_ = options.engine;
    last_max_codes_ = options.max_codes;
    last_thorough_photo_ = options.thorough_photo;
    has_options_ = true;
    options.mode = Mode::AugmentedReality;
    if (options.max_codes > 48) {
        predictor_->reset(); // il Tracker tiene al massimo 48 box; qui rileggiamo tutto
        PredictiveFrameResult result;
        result.detections = scanner_.scan(frame, options);
        result.tracks = tracker_.update(result.detections, timestamp_ms);
        last_tracks_ = result.tracks;
        return result;
    }
    const auto plan = predictor_->plan(frame, last_tracks_, timestamp_ms);
    try {
    PredictiveFrameResult result;
    result.full_scan = plan.full_scan || plan.regions.empty();
    result.scene_changed = plan.scene_changed;
    if (result.full_scan) {
        result.detections = scanner_.scan(frame, options);
    } else {
        const int bpp = bytes_per_pixel(frame.format);
        for (const auto& region : plan.regions) {
            if (region.width <= 0 || region.height <= 0 || region.x < 0 || region.y < 0 ||
                region.x + region.width > frame.width || region.y + region.height > frame.height)
                continue;
            const auto* pixels = frame.data + static_cast<std::size_t>(region.y) * stride +
                                 static_cast<std::size_t>(region.x) * bpp;
            const Frame crop{pixels, region.width, region.height, stride, frame.format};
            auto found = scanner_.scan(crop, options);
            for (auto& code : found) {
                code.box.x = (region.x + code.box.x * region.width) / frame.width;
                code.box.y = (region.y + code.box.y * region.height) / frame.height;
                code.box.w = std::min(1.0 - code.box.x, code.box.w * region.width / frame.width);
                code.box.h = std::min(1.0 - code.box.y, code.box.h * region.height / frame.height);
                bool duplicate = false;
                for (const auto& prior : result.detections)
                    if (overlap_score(prior, code) >= 0.80) { duplicate = true; break; }
                if (!duplicate) result.detections.push_back(std::move(code));
            }
        }
        if (result.detections.empty() && !last_tracks_.empty()) {
            result.detections = scanner_.scan(frame, options);
            result.full_scan = true;
        }
        if (result.detections.size() > options.max_codes)
            result.detections.resize(options.max_codes);
    }
    result.tracks = tracker_.update(result.detections, timestamp_ms);
    last_tracks_ = result.tracks;
    return result;
    } catch (...) {
        predictor_->reset(); // il prossimo frame deve ripartire da una scansione piena
        throw;
    }
}

void PredictiveArSession::reset() {
    tracker_.reset();
    predictor_->reset();
    last_tracks_.clear();
    last_formats_.clear();
    last_max_codes_ = 0;
    last_thorough_photo_ = false;
    has_options_ = false;
}

} // namespace miraOCR
