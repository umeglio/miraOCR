#include "internal/qr_detect.hpp"
#include "internal/qr_decode.hpp"
#include "internal/linear_native.hpp"

#include <array>
#include <cmath>
#include <cstdlib>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr std::array<std::string_view,21> kQr = {
    "111111101100001111111", "100000101101101000001", "101110101111001011101",
    "101110100111001011101", "101110101110101011101", "100000100011101000001",
    "111111101010101111111", "000000000001100000000", "100111111110110010111",
    "010100001110111000001", "001110100110001110111", "001010011101011011000",
    "001111101100000100101", "000000001111101011111", "111111101100110001000",
    "100000101011101010110", "101110101011100010111", "101110101011110100000",
    "101110100110011010011", "100000100000011010010", "111111101101010101010"
};

void draw(std::vector<std::uint8_t>& image, int width, int left, int top, int module, int rotation = 0) {
    for (int y = 0; y < 21; ++y)
        for (int x = 0; x < 21; ++x) {
            if (kQr[y][x] != '1') continue;
            const int rx = rotation == 90 ? 20-y : x;
            const int ry = rotation == 90 ? x : y;
            for (int yy = 0; yy < module; ++yy)
                for (int xx = 0; xx < module; ++xx)
                    image[static_cast<std::size_t>(top + ry*module + yy) * width + left + rx*module + xx] = 0;
        }
}

void draw_contrast(std::vector<std::uint8_t>& image, int width, int left, int top,
                   int module, std::uint8_t light, std::uint8_t dark) {
    const int quiet = 4*module;
    for (int y = top-quiet; y < top+21*module+quiet; ++y)
        for (int x = left-quiet; x < left+21*module+quiet; ++x)
            image[static_cast<std::size_t>(y)*width+x] = light;
    for (int y = 0; y < 21; ++y)
        for (int x = 0; x < 21; ++x) {
            if (kQr[y][x] != '1') continue;
            for (int yy = 0; yy < module; ++yy)
                for (int xx = 0; xx < module; ++xx)
                    image[static_cast<std::size_t>(top+y*module+yy)*width+left+x*module+xx] = dark;
        }
}

void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

void draw_ean8(std::vector<std::uint8_t>& image, int width, int left, int top) {
    constexpr std::array<std::string_view,10> l = {
        "0001101","0011001","0010011","0111101","0100011",
        "0110001","0101111","0111011","0110111","0001011"};
    constexpr std::array<std::string_view,10> r = {
        "1110010","1100110","1101100","1000010","1011100",
        "1001110","1010000","1000100","1001000","1110100"};
    const std::string digits = "48512343";
    std::string bits = "101";
    for (int i = 0; i < 4; ++i) bits += l[static_cast<std::size_t>(digits[i]-'0')];
    bits += "01010";
    for (int i = 4; i < 8; ++i) bits += r[static_cast<std::size_t>(digits[i]-'0')];
    bits += "101";
    for (std::size_t i = 0; i < bits.size(); ++i)
        if (bits[i] == '1')
            for (int y = top; y < top+54; ++y)
                for (int dx = 0; dx < 2; ++dx)
                    image[static_cast<std::size_t>(y)*width+left+static_cast<int>(i)*2+dx] = 0;
}

miraOCR::detail::qr_detect_impl::BinaryImage reference_adaptive(const std::uint8_t* gray,
                                                                int width, int height,
                                                                int stride, int global) {
    using miraOCR::detail::qr_detect_impl::BinaryImage;
    BinaryImage out{width,height,
        std::vector<std::uint8_t>(static_cast<std::size_t>(width)*height),
        std::vector<unsigned>(height,0), std::vector<int>(height,width),
        std::vector<int>(height,0)};
    const int radius = std::clamp(std::min(width,height)/18,12,48);
    const int pitch = width+1;
    std::vector<std::uint64_t> integral(static_cast<std::size_t>(pitch)*(height+1),0);
    for (int y = 0; y < height; ++y) {
        std::uint64_t row_sum = 0;
        const auto* row = gray+static_cast<std::size_t>(y)*stride;
        for (int x = 0; x < width; ++x) {
            row_sum += row[x];
            integral[static_cast<std::size_t>(y+1)*pitch+x+1] =
                integral[static_cast<std::size_t>(y)*pitch+x+1]+row_sum;
        }
    }
    for (int y = 0; y < height; ++y) {
        const int y0 = std::max(0,y-radius), y1 = std::min(height,y+radius+1);
        const auto* row = gray+static_cast<std::size_t>(y)*stride;
        auto* target = out.pixels.data()+static_cast<std::size_t>(y)*width;
        for (int x = 0; x < width; ++x) {
            const int x0 = std::max(0,x-radius), x1 = std::min(width,x+radius+1);
            const auto sum = integral[static_cast<std::size_t>(y1)*pitch+x1]
                           - integral[static_cast<std::size_t>(y0)*pitch+x1]
                           - integral[static_cast<std::size_t>(y1)*pitch+x0]
                           + integral[static_cast<std::size_t>(y0)*pitch+x0];
            const double mean = static_cast<double>(sum)/((x1-x0)*(y1-y0));
            const double threshold = std::max(global*0.53,mean-3.0);
            const std::uint8_t black = row[x] < threshold;
            target[x] = black;
            if (x > 0 && (black ^ target[x-1]) &&
                (std::abs(static_cast<int>(row[x])-row[x-1]) >= 8 ||
                 (x >= 2 && std::abs(static_cast<int>(row[x])-row[x-2]) >= 8))) {
                ++out.row_edges[y];
                out.first_edge[y] = std::min(out.first_edge[y],x);
                out.last_edge[y] = x;
            }
        }
    }
    return out;
}

void require_same_adaptive(const std::uint8_t* gray, int width, int height, int stride) {
    int contrast = 0;
    const int threshold = miraOCR::detail::qr_detect_impl::global_threshold(
        gray,width,height,stride,contrast);
    const auto reference = reference_adaptive(gray,width,height,stride,threshold);
    const auto actual = miraOCR::detail::qr_detect_impl::binarize(
        gray,width,height,stride,true,threshold);
    require(reference.pixels == actual.pixels &&
            reference.row_edges == actual.row_edges &&
            reference.first_edge == actual.first_edge &&
            reference.last_edge == actual.last_edge,
            "Binarizzazione adattiva diversa dal riferimento integral image");
}

} // namespace

int main() {
    try {
        constexpr int width = 560, height = 300;
        std::vector<std::uint8_t> image(static_cast<std::size_t>(width) * height, 255);
        draw(image,width,24,32,8);
        draw(image,width,344,80,7,90);
        const auto found = miraOCR::detail::find_qr_candidates(image.data(),width,height,width,20);
        bool first = false, second = false;
        for (const auto& candidate : found) {
            if (candidate.side != 21) continue;
            int errors = 0;
            const bool rotated = candidate.x > 300;
            for (int y = 0; y < 21; ++y)
                for (int x = 0; x < 21; ++x) {
                    // I tre finder riportano la matrice nell'orientamento QR canonico.
                    const bool expected = kQr[y][x] == '1';
                    errors += (candidate.modules[static_cast<std::size_t>(y*21+x)] != 0) != expected;
                }
            if (errors > 1) continue;
            if (!rotated && candidate.x < 250) first = true;
            if (rotated) second = true;
        }
        require(first, "Primo QR non rilevato");
        require(second, "Secondo QR ruotato non rilevato");
        std::vector<std::uint8_t> base(232u * 232u, 255);
        draw(base,232,32,32,8);
        require_same_adaptive(base.data(),232,232,232);
        std::vector<std::uint8_t> random_gray(97u*83u);
        for (int y = 0; y < 83; ++y)
            for (int x = 0; x < 97; ++x)
                random_gray[static_cast<std::size_t>(y)*97+x] =
                    static_cast<std::uint8_t>((x*37+y*53+x*y*7) & 255);
        require_same_adaptive(random_gray.data(),97,83,97);
        const std::uint8_t single_pixel = 137;
        require_same_adaptive(&single_pixel,1,1,1);
        require(miraOCR::detail::quick_qr_hint(base.data(),232,232,232),
                "Predittore QR non prioritizza ROI frontale");
        require(miraOCR::detail::quick_finder_ratio_hint(base.data(),232,232,232),
                "Finder ratio non prioritizza ROI frontale");
        require(miraOCR::detail::quick_any_qr_hint(base.data(),232,232,232),
                "Hint a tile non vede QR frontale");
        require(miraOCR::detail::has_possible_qr_row_edges(base.data(),232,232,232),
                "Certificato negativo scarta QR frontale");
        const auto quick = miraOCR::detail::quick_qr_candidates(base.data(),232,232,232,1);
        miraOCR::detail::QrPayload quick_payload;
        require(quick.size() == 1 &&
                miraOCR::detail::decode_qr_modules(quick[0].modules,quick[0].side,quick_payload) &&
                quick_payload.text == "OCRCPP-QR-TEST", "Percorso QR rapido non legge ROI frontale");
        for (int variant = 0; variant < 4; ++variant) {
            auto malformed = quick[0];
            if (variant == 0) malformed.side = 0;
            if (variant == 1) malformed.x = std::numeric_limits<double>::quiet_NaN();
            if (variant == 2) malformed.w = std::numeric_limits<double>::infinity();
            if (variant == 3) malformed.y = -1;
            require(!miraOCR::detail::quick_qr_covers_all_edges(
                        base.data(),232,232,232,malformed) &&
                    !miraOCR::detail::quick_qrs_cover_all_edges(
                        base.data(),232,232,232,{quick[0],malformed}),
                    "Certificato QR accetta bounding box malformato");
        }
        const auto may_linear = [](const std::uint8_t* image, int w, int h, int stride) {
            return miraOCR::detail::may_have_linear_code(image,w,h,stride);
        };
        require(miraOCR::detail::quick_qr_covers_all_supported_codes(
                    base.data(),232,232,232,quick[0],may_linear),
                "Certificato matrice residua rifiuta QR puro");
        require(miraOCR::detail::quick_qr_covers_all_edges(base.data(),232,232,232,quick[0]),
                "ROI QR pura contiene bordi esterni inattesi");
        std::vector<std::uint8_t> low_roi(256u * 256u, 210);
        draw_contrast(low_roi,256,44,44,8,200,176);
        require_same_adaptive(low_roi.data(),256,256,256);
        require(miraOCR::detail::quick_qr_hint(low_roi.data(),256,256,256),
                "Predittore QR non prioritizza ROI poco contrastata");
        require(miraOCR::detail::quick_finder_ratio_hint(low_roi.data(),256,256,256),
                "Finder ratio non prioritizza ROI poco contrastata");
        require(miraOCR::detail::quick_any_qr_hint(low_roi.data(),256,256,256),
                "Hint a tile non vede QR poco contrastato");
        const auto quick_low = miraOCR::detail::quick_qr_candidates(low_roi.data(),256,256,256,1);
        miraOCR::detail::QrPayload quick_low_payload;
        require(quick_low.size() == 1 &&
                miraOCR::detail::decode_qr_modules(quick_low[0].modules,quick_low[0].side,quick_low_payload) &&
                quick_low_payload.text == "OCRCPP-QR-TEST", "Percorso QR rapido non legge ROI poco contrastata");
        require(miraOCR::detail::quick_qr_covers_all_supported_codes(
                    low_roi.data(),256,256,256,quick_low[0],may_linear),
                "Certificato matrice residua rifiuta QR puro poco contrastato");
        require(miraOCR::detail::quick_qr_covers_all_edges(low_roi.data(),256,256,256,quick_low[0]),
                "ROI QR poco contrastata contiene bordi esterni inattesi");
        std::vector<std::uint8_t> low_probe(640u * 360u);
        for (int y = 0; y < 360; ++y)
            for (int x = 0; x < 640; ++x) {
                const int noise = ((x*17 + y*31 + ((x*y) % 29)) % 7) - 3;
                low_probe[static_cast<std::size_t>(y)*640+x] =
                    static_cast<std::uint8_t>(std::clamp(210+x/80-y/120+noise,0,255));
            }
        draw_contrast(low_probe,640,300,80,5,200,176);
        require(miraOCR::detail::quick_qr_hint(low_probe.data(),640,360,640),
                "Predittore QR perde il probe 640 poco contrastato");
        const auto quick_probe = miraOCR::detail::quick_qr_candidates(low_probe.data(),640,360,640,1);
        miraOCR::detail::QrPayload quick_probe_payload;
        require(quick_probe.size() == 1 &&
                miraOCR::detail::decode_qr_modules(quick_probe[0].modules,quick_probe[0].side,quick_probe_payload) &&
                quick_probe_payload.text == "OCRCPP-QR-TEST", "Percorso QR rapido perde il probe 640 poco contrastato");
        std::vector<std::uint8_t> vertical_only(640u * 360u,242);
        for (int y = 80; y < 300; ++y)
            if ((y/3) % 2 == 0)
                for (int x = 300; x < 400; ++x)
                    vertical_only[static_cast<std::size_t>(y)*640+x] = 24;
        require_same_adaptive(vertical_only.data(),640,360,640);
        require(!miraOCR::detail::quick_qr_hint(vertical_only.data(),640,360,640),
                "Predittore QR anticipa Code128 ruotato");
        require(!miraOCR::detail::quick_finder_ratio_hint(vertical_only.data(),640,360,640),
                "Finder ratio anticipa barre ruotate");
        require(!miraOCR::detail::quick_any_qr_hint(vertical_only.data(),640,360,640),
                "Hint a tile anticipa barre ruotate");
        require(!miraOCR::detail::has_possible_qr_row_edges(vertical_only.data(),640,360,640),
                "Certificato negativo non scarta barre ruotate");
        std::vector<std::uint8_t> tilted(320u * 320u, 255);
        const double angle = 17.0 * 3.14159265358979323846 / 180.0;
        const double cc = std::cos(angle), ss = std::sin(angle);
        for (int y = 0; y < 320; ++y)
            for (int x = 0; x < 320; ++x) {
                const double dx = x-160.0, dy = y-160.0;
                const int sx = static_cast<int>(std::round(cc*dx + ss*dy + 116.0));
                const int sy = static_cast<int>(std::round(-ss*dx + cc*dy + 116.0));
                if (sx >= 0 && sy >= 0 && sx < 232 && sy < 232)
                    tilted[static_cast<std::size_t>(y)*320+x] = base[static_cast<std::size_t>(sy)*232+sx];
            }
        const auto angled = miraOCR::detail::find_qr_candidates(tilted.data(),320,320,320,20);
        bool tilted_ok = false;
        for (const auto& candidate : angled) {
            if (candidate.side != 21) continue;
            int errors = 0;
            for (int y = 0; y < 21; ++y)
                for (int x = 0; x < 21; ++x)
                    errors += (candidate.modules[static_cast<std::size_t>(y*21+x)] != 0) != (kQr[y][x] == '1');
            tilted_ok = tilted_ok || errors < 8;
        }
        require(tilted_ok, "QR inclinato di 17 gradi non campionato");
        for (int y = 0; y < 320; ++y)
            for (int x = 0; x < 320; ++x) {
                auto& pixel = tilted[static_cast<std::size_t>(y)*320+x];
                pixel = pixel < 128
                    ? static_cast<std::uint8_t>(18 + x/10 + y/16)
                    : static_cast<std::uint8_t>(190 + x/8 - y/10);
            }
        const auto shaded = miraOCR::detail::find_qr_candidates(tilted.data(),320,320,320,20);
        require(!shaded.empty(), "QR inclinato con gradiente non rilevato");
        std::vector<std::uint8_t> uneven(640u * 300u, 220);
        for (int y = 0; y < 300; ++y)
            for (int x = 320; x < 640; ++x)
                uneven[static_cast<std::size_t>(y)*640+x] = 100;
        draw(uneven,640,40,55,8);
        draw(uneven,640,400,72,7);
        for (int y = 0; y < 300; ++y)
            for (int x = 0; x < 640; ++x) {
                auto& pixel = uneven[static_cast<std::size_t>(y)*640+x];
                if (x < 320 && pixel == 0) pixel = 100;
            }
        const auto mixed = miraOCR::detail::find_qr_candidates(uneven.data(),640,300,640,20);
        bool light = false, shadow = false;
        for (const auto& candidate : mixed) {
            if (candidate.side != 21) continue;
            if (candidate.x < 320) light = true;
            if (candidate.x >= 320) shadow = true;
        }
        if (!(light && shadow)) {
            int contrast = 0;
            const int threshold = miraOCR::detail::qr_detect_impl::global_threshold(uneven.data(),640,300,640,contrast);
            const auto global = miraOCR::detail::qr_detect_impl::candidates_from_image(
                miraOCR::detail::qr_detect_impl::binarize(uneven.data(),640,300,640,false,threshold),20);
            const auto adaptive = miraOCR::detail::qr_detect_impl::candidates_from_image(
                miraOCR::detail::qr_detect_impl::binarize(uneven.data(),640,300,640,true,threshold),20);
            std::cerr << "mixed=" << mixed.size() << " global=" << global.size()
                      << " adaptive=" << adaptive.size() << " threshold=" << threshold << '\n';
            for (const auto& c : adaptive) std::cerr << "adaptive x=" << c.x << '\n';
        }
        require(light && shadow, "Due QR con esposizioni opposte non rilevati entrambi");
        std::vector<std::uint8_t> tiny(1280u * 720u, 255);
        draw(tiny,1280,103,127,2);
        draw(tiny,1280,652,248,2);
        draw(tiny,1280,1113,501,2);
        require_same_adaptive(tiny.data(),1280,720,1280);
        const auto small = miraOCR::detail::find_qr_candidates(tiny.data(),1280,720,1280,20);
        bool small_ok[3] = {false,false,false};
        for (const auto& candidate : small) {
            if (candidate.side != 21) continue;
            int errors = 0;
            for (int y = 0; y < 21; ++y)
                for (int x = 0; x < 21; ++x)
                    errors += (candidate.modules[static_cast<std::size_t>(y*21+x)] != 0) != (kQr[y][x] == '1');
            if (errors < 8) {
                if (candidate.x < 300) small_ok[0] = true;
                else if (candidate.x < 900) small_ok[1] = true;
                else small_ok[2] = true;
            }
        }
        require(small_ok[0] && small_ok[1] && small_ok[2],
                "Tre QR piccoli in posizioni diverse non campionati");
        require(miraOCR::detail::quick_any_qr_hint(tiny.data(),1280,720,1280),
                "Hint a tile non vede QR piccoli nel frame grande");
        require(miraOCR::detail::has_possible_qr_row_edges(tiny.data(),1280,720,1280),
                "Certificato negativo scarta QR piccoli");
        std::vector<std::uint8_t> low_contrast(640u * 360u,245);
        for (int bit = 0; bit < 95; ++bit) {
            if ((bit % 3) == 1) continue;
            for (int y = 40; y < 130; ++y)
                for (int dx = 0; dx < 2; ++dx)
                    low_contrast[static_cast<std::size_t>(y)*640+50+bit*2+dx] = 24;
        }
        draw(low_contrast,640,420,145,6);
        for (int y = 145; y < 145+126; ++y)
            for (int x = 420; x < 420+126; ++x) {
                auto& pixel = low_contrast[static_cast<std::size_t>(y)*640+x];
                if (pixel == 0) pixel = 231;
            }
        const auto faint = miraOCR::detail::find_qr_candidates(low_contrast.data(),640,360,640,20);
        bool faint_ok = false;
        for (const auto& candidate : faint) faint_ok = faint_ok || (candidate.side == 21 && candidate.x > 400);
        require(faint_ok, "QR poco contrastato accanto a barre scure non rilevato");
        std::vector<std::uint8_t> shadow_pair(640u * 360u);
        for (int y = 0; y < 360; ++y)
            for (int x = 0; x < 640; ++x) {
                const int noise = ((x*17 + y*31 + ((x*y) % 29)) % 7) - 3;
                shadow_pair[static_cast<std::size_t>(y)*640+x] =
                    static_cast<std::uint8_t>(std::clamp(210+x/80-y/120+noise,0,255));
            }
        require(!miraOCR::detail::has_possible_qr_row_edges(shadow_pair.data(),640,360,640),
                "Certificato negativo non scarta rumore senza codici");
        draw_contrast(shadow_pair,640,70,50,5,245,20);
        draw_contrast(shadow_pair,640,410,160,4,180,150);
        require_same_adaptive(shadow_pair.data(),640,360,640);
        require(miraOCR::detail::has_possible_qr_row_edges(shadow_pair.data(),640,360,640),
                "Certificato negativo scarta coppia QR in ombra");
        const auto pair = miraOCR::detail::find_qr_candidates(shadow_pair.data(),640,360,640,20);
        bool bright_ok = false, shadow_ok = false;
        for (const auto& candidate : pair) {
            miraOCR::detail::QrPayload payload;
            if (candidate.side != 21 ||
                !miraOCR::detail::decode_qr_modules(candidate.modules,candidate.side,payload) ||
                payload.text != "OCRCPP-QR-TEST") continue;
            if (candidate.x < 300) bright_ok = true;
            else shadow_ok = true;
        }
        require(bright_ok && shadow_ok, "Coppia QR disgiunta: simbolo in ombra perso");
        require(miraOCR::detail::quick_any_qr_hint(shadow_pair.data(),640,360,640),
                "Hint a tile non vede la coppia in ombra");
        require(miraOCR::detail::quick_finder_ratio_hint(shadow_pair.data(),640,360,640),
                "Finder ratio non vede la coppia in ombra");
        const auto first_pair = miraOCR::detail::quick_qr_candidates(shadow_pair.data(),640,360,640,1);
        require(first_pair.size() == 1 &&
                !miraOCR::detail::quick_qr_covers_all_edges(shadow_pair.data(),640,360,640,first_pair[0]),
                "ROI rapida nasconde il secondo QR in ombra");
        std::vector<std::uint8_t> qr_with_ean(320u*320u,255);
        draw_contrast(qr_with_ean,320,40,40,4,255,0);
        draw_ean8(qr_with_ean,320,160,210);
        const auto mixed_codes = miraOCR::detail::find_qr_candidates(qr_with_ean.data(),320,320,320,8);
        require(!mixed_codes.empty() &&
                !miraOCR::detail::quick_qr_covers_all_edges(qr_with_ean.data(),320,320,320,mixed_codes[0]),
                "ROI QR pura nasconde un EAN-8 esterno");
        require(!mixed_codes.empty() &&
                !miraOCR::detail::quick_qr_covers_all_supported_codes(
                    qr_with_ean.data(),320,320,320,mixed_codes[0],may_linear),
                "Certificato matrice residua nasconde EAN-8 esterno");
        std::vector<std::uint8_t> qr_with_ramps(320u*320u,200);
        draw_contrast(qr_with_ramps,320,40,40,4,200,0);
        for (int y = 200; y < 250; ++y) {
            auto* row = qr_with_ramps.data()+static_cast<std::size_t>(y)*320;
            for (int k = 0; k < 8; ++k) {
                const int x = 160+k*16;
                row[x] = 193; row[x+1] = 200; // salti x-1 da 7 ripetuti
                row[x+4] = 195; row[x+5] = 190; row[x+6] = 195; // x-2 da 10
            }
        }
        const auto ramp_codes = miraOCR::detail::find_qr_candidates(qr_with_ramps.data(),320,320,320,8);
        require(!ramp_codes.empty() &&
                !miraOCR::detail::quick_qr_covers_all_edges(qr_with_ramps.data(),320,320,320,ramp_codes[0]),
                "ROI QR pura ignora bordi da 7 e da distanza due");
        std::vector<std::uint8_t> qr_with_faint(320u*320u,255);
        draw_contrast(qr_with_faint,320,40,40,4,255,0);
        draw_contrast(qr_with_faint,320,190,190,4,200,176);
        const auto two_qr = miraOCR::detail::find_qr_candidates(qr_with_faint.data(),320,320,320,8);
        require(!two_qr.empty() &&
                !miraOCR::detail::quick_qr_covers_all_edges(qr_with_faint.data(),320,320,320,two_qr[0]),
                "ROI QR pura nasconde un secondo QR poco contrastato");
        require(!two_qr.empty() &&
                !miraOCR::detail::quick_qr_covers_all_supported_codes(
                    qr_with_faint.data(),320,320,320,two_qr[0],may_linear),
                "Certificato matrice residua nasconde secondo QR esterno");
        std::vector<std::uint8_t> qr_overlap(320u*320u,255);
        draw_contrast(qr_overlap,320,40,40,4,255,0);
        draw_contrast(qr_overlap,320,125,80,2,200,176);
        const auto first_overlap = miraOCR::detail::find_qr_candidates(qr_overlap.data(),320,320,320,8);
        bool overlap_rejected = false;
        for (const auto& candidate : first_overlap)
            if (candidate.x < 100 && !miraOCR::detail::quick_qr_covers_all_supported_codes(
                    qr_overlap.data(),320,320,320,candidate,may_linear)) overlap_rejected = true;
        require(overlap_rejected, "Certificato matrice residua nasconde QR nella quiet zone");
        const auto validate = [](const miraOCR::detail::QrCandidate& candidate) {
            miraOCR::detail::QrPayload payload;
            return miraOCR::detail::decode_qr_modules(candidate.modules,candidate.side,payload) &&
                   payload.text == "OCRCPP-QR-TEST";
        };
        // Il limite negativo copre i finder globale/adattivo, non quick_square
        // su una tile: questo QR leggibile non deve essere scartato dal limite.
        std::vector<std::uint8_t> tile_only(640u*360u,255);
        for (int y = 0; y < 330; ++y)
            for (int x = 180; x < 550; ++x)
                tile_only[static_cast<std::size_t>(y)*640+x] = 170;
        draw_contrast(tile_only,640,300,80,5,90,20);
        int tile_contrast = 0;
        const int tile_threshold = miraOCR::detail::qr_detect_impl::global_threshold(
            tile_only.data(),640,360,640,tile_contrast);
        require(tile_threshold == 170,
                "Fixture QR a tile: soglia globale inattesa");
        require(miraOCR::detail::qr_finder_rows_impossible(
                    tile_only.data(),640,360,640,tile_threshold),
                "Fixture QR a tile: limite negativo non esercitato");
        const auto tile_validated = miraOCR::detail::find_qr_candidates_validated(
            tile_only.data(),640,360,640,20,validate);
        require(tile_validated.size() == 1 && validate(tile_validated.front()),
                "Limite negativo scarta un QR valido trovato sulla tile");
        const auto parity_2d = [](const std::uint8_t* gray, int w, int h) {
            int contrast = 0;
            const int threshold = miraOCR::detail::qr_detect_impl::global_threshold(
                gray,w,h,w,contrast);
            const auto global = miraOCR::detail::qr_detect_impl::binarize(
                gray,w,h,w,false,threshold);
            const bool original = miraOCR::detail::qr_detect_impl::has_two_dimensional_edges(
                gray,w,h,w,global);
            const bool direct = miraOCR::detail::qr_linear_negative_impl::two_dimensional_edges_direct(
                gray,w,h,w,threshold);
            require(original == direct, "Predicato 2D diretto diverso dal detector completo");
            if (miraOCR::detail::qr_linear_negative_impl::negative_before_full(
                    gray,w,h,w,threshold))
                require(!original && miraOCR::detail::qr_detect_impl::find_finders(global).empty(),
                        "Certificato EAN scarta un finder globale");
        };
        std::vector<std::uint8_t> ean_only(640u*360u,242);
        draw_ean8(ean_only,640,150,130);
        parity_2d(ean_only.data(),640,360);
        int ean_contrast = 0;
        const int ean_threshold = miraOCR::detail::qr_detect_impl::global_threshold(
            ean_only.data(),640,360,640,ean_contrast);
        require(miraOCR::detail::qr_linear_negative_impl::negative_before_full(
                    ean_only.data(),640,360,640,ean_threshold),
                "Certificato EAN non scarta un frame con sole barre");
        parity_2d(tile_only.data(),640,360);
        parity_2d(low_probe.data(),640,360);
        parity_2d(shadow_pair.data(),640,360);
        parity_2d(tiny.data(),1280,720);
        parity_2d(vertical_only.data(),640,360);
        require(!miraOCR::detail::qr_linear_negative_impl::negative_before_full(
                    low_roi.data(),256,256,256,198),
                "Certificato EAN salta la terza soglia proiettiva");
        require(miraOCR::detail::find_qr_candidates_validated(
                    shadow_pair.data(),640,360,640,20,validate).size() == 2,
                "Predizione a tile perde QR in ombra");
        require(miraOCR::detail::find_qr_candidates_validated(
                    tiny.data(),1280,720,1280,20,validate).size() >= 3,
                "Predizione a tile perde QR piccoli");
        require(miraOCR::detail::find_qr_candidates_validated(
                    low_roi.data(),256,256,256,20,validate).size() == 1,
                "Predizione a tile perde QR poco contrastato");
        require(miraOCR::detail::find_qr_candidates_validated(
                    vertical_only.data(),640,360,640,20,validate).empty(),
                "Predizione a tile crea falso QR su barre ruotate");
        int full_pairs = 0;
        for (int module : {2,3}) for (int phase = 0; phase < 32; ++phase) {
            std::vector<std::uint8_t> frame(640u*360u,210);
            draw_contrast(frame,640,50,50,5,245,20);
            const int second_x = 390+phase;
            const int second_y = 160+((phase*7)&31);
            draw_contrast(frame,640,second_x,second_y,module,180,150);
            const auto full = miraOCR::detail::find_qr_candidates(frame.data(),640,360,640,20);
            const auto predicted = miraOCR::detail::find_qr_candidates_validated(
                frame.data(),640,360,640,20,validate);
            const auto valid_count = [&](const std::vector<miraOCR::detail::QrCandidate>& all) {
                return static_cast<int>(std::count_if(all.begin(),all.end(),validate));
            };
            const int full_count = valid_count(full), predicted_count = valid_count(predicted);
            if (full_count == 2) ++full_pairs;
            if (predicted_count < full_count)
                throw std::runtime_error("Predizione perde QR piccolo modulo " +
                    std::to_string(module) + " fase " + std::to_string(phase));
        }
        require(full_pairs > 0, "Differenziale QR piccoli non ha coperto coppie leggibili");
        if (const char* wrinkle_path = std::getenv("MIRAOCR_REAL_QR_WRINKLE_RAW")) {
            std::ifstream in(wrinkle_path,std::ios::binary);
            std::vector<std::uint8_t> real(240u*240u);
            require(static_cast<bool>(in.read(reinterpret_cast<char*>(real.data()),real.size())),
                    "Fixture QR reale wrinkle incompleta");
            const auto real_codes = miraOCR::detail::find_qr_candidates_validated(
                real.data(),240,240,240,8,[](const miraOCR::detail::QrCandidate& candidate) {
                    miraOCR::detail::QrPayload payload;
                    return miraOCR::detail::decode_qr_modules(candidate.modules,candidate.side,payload) &&
                           payload.text == "Google Print Ads - T.G.I.A.F. - January 31, 2008";
                });
            require(!real_codes.empty(), "QR reale wrinkle non decodificato");
        }
        if (const char* tilt_path = std::getenv("MIRAOCR_REAL_QR_TILT_RAW")) {
            std::ifstream in(tilt_path,std::ios::binary);
            std::vector<std::uint8_t> real(95u*75u);
            require(static_cast<bool>(in.read(reinterpret_cast<char*>(real.data()),real.size())),
                    "Fixture QR reale tilt incompleta");
            const auto real_codes = miraOCR::detail::find_qr_candidates_validated(
                real.data(),95,75,95,8,[](const miraOCR::detail::QrCandidate& candidate) {
                    miraOCR::detail::QrPayload payload;
                    return miraOCR::detail::decode_qr_modules(candidate.modules,candidate.side,payload) &&
                           payload.text == "VERSION 1 6CM";
                });
            require(!real_codes.empty(), "QR reale tilt non decodificato");
        }
        if (const char* shadow_path = std::getenv("MIRAOCR_REAL_QR_SHADOW_RAW")) {
            std::ifstream in(shadow_path,std::ios::binary);
            std::vector<std::uint8_t> real(240u*240u);
            require(static_cast<bool>(in.read(reinterpret_cast<char*>(real.data()),real.size())),
                    "Fixture QR reale shadow incompleta");
            const auto real_codes = miraOCR::detail::find_qr_candidates_validated(
                real.data(),240,240,240,8,[](const miraOCR::detail::QrCandidate& candidate) {
                    miraOCR::detail::QrPayload payload;
                    const auto digest = [](std::string_view value) {
                        std::uint64_t hash = 14695981039346656037ull;
                        for (unsigned char byte : value)
                            hash = (hash ^ byte) * 1099511628211ull;
                        return hash;
                    };
                    return miraOCR::detail::decode_qr_modules(candidate.modules,candidate.side,payload) &&
                           digest(payload.text) == 0x0344f30a5f73840dull;
                });
            require(!real_codes.empty(), "QR reale shadow non decodificato");
        }
        std::cout << "OK QR detect: " << found.size() << " candidati, due simboli\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL QR detect: " << e.what() << '\n';
        return 1;
    }
}
