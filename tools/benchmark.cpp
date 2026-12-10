#include "miraOCR.hpp"
#include "internal/linear_native.hpp"
#include "internal/qr_detect.hpp"
#include "internal/qr_decode.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <ctime>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

constexpr std::array<std::string_view, 10> L = {
    "0001101", "0011001", "0010011", "0111101", "0100011",
    "0110001", "0101111", "0111011", "0110111", "0001011"
};
constexpr std::array<std::string_view, 10> G = {
    "0100111", "0110011", "0011011", "0100001", "0011101",
    "0111001", "0000101", "0010001", "0001001", "0010111"
};
constexpr std::array<std::string_view, 10> R = {
    "1110010", "1100110", "1101100", "1000010", "1011100",
    "1001110", "1010000", "1000100", "1001000", "1110100"
};
constexpr std::array<std::string_view, 10> PARITY = {
    "LLLLLL", "LLGLGG", "LLGGLG", "LLGGGL", "LGLLGG",
    "LGGLLG", "LGGGLL", "LGLGLG", "LGLGGL", "LGGLGL"
};

// QR Model 2 v1/M usato anche dallo smoke, testo OCRCPP-QR-TEST.
constexpr std::array<std::string_view, 21> QR = {
    "111111101100001111111",
    "100000101101101000001",
    "101110101111001011101",
    "101110100111001011101",
    "101110101110101011101",
    "100000100011101000001",
    "111111101010101111111",
    "000000000001100000000",
    "100111111110110010111",
    "010100001110111000001",
    "001110100110001110111",
    "001010011101011011000",
    "001111101100000100101",
    "000000001111101011111",
    "111111101100110001000",
    "100000101011101010110",
    "101110101011100010111",
    "101110101011110100000",
    "101110100110011010011",
    "100000100000011010010",
    "111111101101010101010"
};

std::string ean13(std::string_view text) {
    if (text.size() != 13) throw std::invalid_argument("EAN-13 del benchmark non valido");
    std::string bits = "101";
    const auto parity = PARITY[static_cast<std::size_t>(text[0]-'0')];
    for (int i = 1; i < 7; ++i) {
        const auto digit = static_cast<std::size_t>(text[static_cast<std::size_t>(i)]-'0');
        bits += parity[static_cast<std::size_t>(i-1)] == 'L' ? L[digit] : G[digit];
    }
    bits += "01010";
    for (int i = 7; i < 13; ++i)
        bits += R[static_cast<std::size_t>(text[static_cast<std::size_t>(i)]-'0')];
    bits += "101";
    return bits;
}

std::string ean8(std::string_view text) {
    if (text.size() != 8) throw std::invalid_argument("EAN-8 del benchmark non valido");
    std::string bits = "101";
    for (int i = 0; i < 4; ++i)
        bits += L[static_cast<std::size_t>(text[static_cast<std::size_t>(i)]-'0')];
    bits += "01010";
    for (int i = 4; i < 8; ++i)
        bits += R[static_cast<std::size_t>(text[static_cast<std::size_t>(i)]-'0')];
    bits += "101";
    return bits;
}

std::string upce() {
    // UPC-E 0-425261-4: parita' GS1 del check digit 4 = B A B B A A.
    const std::string digits = "425261";
    const std::string parity = "GLGGLL";
    std::string bits = "101";
    for (int i = 0; i < 6; ++i) {
        const auto digit = static_cast<std::size_t>(digits[static_cast<std::size_t>(i)]-'0');
        bits += parity[static_cast<std::size_t>(i)] == 'L' ? L[digit] : G[digit];
    }
    return bits + "010101";
}

std::string code128_b_ab() {
    // Start B (104), A (33), B (34), checksum (102), stop (106).
    constexpr std::array<std::string_view, 5> widths = {
        "211214", "111323", "131123", "411131", "2331112"
    };
    std::string bits;
    for (const auto pattern : widths)
        for (std::size_t i = 0; i < pattern.size(); ++i)
            bits.append(static_cast<std::size_t>(pattern[i]-'0'), i % 2 ? '0' : '1');
    return bits;
}

struct Image {
    int width = 0, height = 0;
    std::vector<std::uint8_t> pixels;
    explicit Image(int w, int h) : width(w), height(h), pixels(static_cast<std::size_t>(w)*h) {
        // Fondo con lieve gradiente e rumore deterministico da sensore.
        for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
            const int noise = ((x*17 + y*31 + ((x*y) % 29)) % 7) - 3;
            pixels[static_cast<std::size_t>(y)*w+x] =
                static_cast<std::uint8_t>(std::clamp(210 + x/80 - y/120 + noise, 0, 255));
        }
    }
    void rect(int x, int y, int w, int h, std::uint8_t value) {
        if (x < 0 || y < 0 || x+w > width || y+h > height)
            throw std::invalid_argument("fixture fuori frame");
        for (int yy = y; yy < y+h; ++yy)
            for (int xx = x; xx < x+w; ++xx)
                pixels[static_cast<std::size_t>(yy)*width+xx] = value;
    }
    void linear(int x, int y, int module, int bar_height, std::string_view bits) {
        const int quiet = 12 * module;
        rect(x-quiet, y-12, static_cast<int>(bits.size())*module+2*quiet,
             bar_height+24, 242);
        for (std::size_t index = 0; index < bits.size(); ++index) {
            if (bits[index] != '1') continue;
            rect(x + static_cast<int>(index)*module, y, module, bar_height, 24);
        }
    }
    void qr(int x, int y, int module) {
        const int quiet = 4*module;
        rect(x-quiet,y-quiet,21*module+2*quiet,21*module+2*quiet,245);
        for (int row = 0; row < 21; ++row)
            for (int col = 0; col < 21; ++col)
                if (QR[static_cast<std::size_t>(row)][static_cast<std::size_t>(col)] == '1')
                    rect(x+col*module,y+row*module,module,module,20);
    }
    miraOCR::Frame frame() const {
        return {pixels.data(),width,height,width,miraOCR::PixelFormat::Gray8};
    }
};

struct Scenario {
    std::string name;
    Image image;
    int expected_codes = 0;
};

std::vector<Scenario> make_scenarios() {
    std::vector<Scenario> cases;
    {
        Image roi(512,192);
        roi.linear(96,56,3,80,ean13("5901234123457"));
        cases.push_back({"roi_ean_single",std::move(roi),1});
    }
    {
        Image roi(256,256);
        roi.qr(44,44,8);
        cases.push_back({"roi_qr_single",std::move(roi),1});
    }
    {
        Image image(640,360);
        image.linear(64,130,4,90,ean13("5901234123457"));
        cases.push_back({"640x360_ean_single",std::move(image),1});
    }
    {
        Image image(640,360);
        image.linear(50,38,2,80,ean13("5901234123457"));
        image.linear(340,42,3,75,ean8("48512343"));
        image.qr(65,180,6);
        image.linear(364,225,3,70,upce());
        cases.push_back({"640x360_multi",std::move(image),4});
    }
    {
        Image image(1280,720);
        image.linear(92,170,4,145,ean13("5901234123457"));
        cases.push_back({"1280x720_ean_single",std::move(image),1});
    }
    {
        Image image(1280,720);
        image.linear(92,120,4,145,ean13("5901234123457"));
        image.linear(790,115,4,140,ean13("0456314319671"));
        image.linear(110,430,4,120,code128_b_ab());
        image.linear(510,450,4,110,upce());
        image.qr(980,390,8);
        cases.push_back({"1280x720_multi",std::move(image),5});
    }
    cases.push_back({"640x360_empty",Image(640,360),0});
    cases.push_back({"1280x720_empty",Image(1280,720),0});
    return cases;
}

std::string timestamp_local() {
    const std::time_t now = std::time(nullptr);
    std::tm local{}, utc{};
#ifdef _WIN32
    localtime_s(&local,&now);
    gmtime_s(&utc,&now);
#else
    localtime_r(&now,&local);
    gmtime_r(&now,&utc);
#endif
    const auto local_epoch = std::mktime(&local);
    const auto utc_as_local = std::mktime(&utc);
    const auto offset_minutes = static_cast<int>(std::difftime(local_epoch,utc_as_local)/60);
    const int absolute = std::abs(offset_minutes);
    std::ostringstream out;
    out << std::put_time(&local,"%Y-%m-%d %H:%M:%S")
        << (offset_minutes < 0 ? '-' : '+')
        << std::setw(2) << std::setfill('0') << absolute/60 << ':'
        << std::setw(2) << std::setfill('0') << absolute%60;
    return out.str();
}

std::uint64_t code_checksum(const std::vector<miraOCR::Code>& codes) {
    std::uint64_t value = codes.size()+0x9e3779b97f4a7c15ull;
    for (const auto& code : codes) {
        for (unsigned char c : code.format) value = value*131 + c;
        for (unsigned char c : code.text) value = value*131 + c;
        value = value*131 + static_cast<std::uint64_t>(code.box.x*1000000.0);
        value = value*131 + static_cast<std::uint64_t>(code.box.y*1000000.0);
        value = value*131 + code.hits;
    }
    return value;
}

std::uint64_t code_checksum(const std::vector<miraOCR::detail::LinearHit>& codes) {
    std::uint64_t value = codes.size()+0x9e3779b97f4a7c15ull;
    for (const auto& code : codes) {
        for (unsigned char c : code.format) value = value*131 + c;
        for (unsigned char c : code.text) value = value*131 + c;
        value = value*131 + static_cast<std::uint64_t>(code.x*1000.0);
        value = value*131 + static_cast<std::uint64_t>(code.y*1000.0);
    }
    return value;
}

std::uint64_t code_checksum(const std::vector<miraOCR::detail::QrCandidate>& codes) {
    std::uint64_t value = codes.size()+0x9e3779b97f4a7c15ull;
    for (const auto& code : codes) {
        value = value*131 + code.side;
        value = value*131 + static_cast<std::uint64_t>(code.x*1000.0);
        value = value*131 + static_cast<std::uint64_t>(code.y*1000.0);
        for (const auto module : code.modules) value = value*131 + module;
    }
    return value;
}

std::uint64_t code_checksum(const std::vector<miraOCR::detail::QrPayload>& codes) {
    std::uint64_t value = codes.size()+0x9e3779b97f4a7c15ull;
    for (const auto& code : codes)
        for (unsigned char c : code.text) value = value*131 + c;
    return value;
}

struct Summary {
    double minimum = 0, p50 = 0, p95 = 0, mean = 0;
    int codes_min = 0, codes_max = 0;
    double codes_mean = 0;
    std::uint64_t checksum = 0;
};

template <typename Call>
Summary measure(Call&& call, int warmup, int samples) {
    volatile std::uint64_t guard = 0;
    for (int i = 0; i < warmup; ++i)
        guard = (guard ^ code_checksum(call(i))) * 1099511628211ull;
    std::vector<double> elapsed;
    std::vector<int> counts;
    elapsed.reserve(static_cast<std::size_t>(samples));
    counts.reserve(static_cast<std::size_t>(samples));
    for (int i = 0; i < samples; ++i) {
        const auto start = std::chrono::steady_clock::now();
        const auto codes = call(warmup+i);
        const auto end = std::chrono::steady_clock::now();
        elapsed.push_back(std::chrono::duration<double,std::milli>(end-start).count());
        counts.push_back(static_cast<int>(codes.size()));
        guard = (guard ^ (code_checksum(codes)+static_cast<std::uint64_t>(i))) * 1099511628211ull;
    }
    std::sort(elapsed.begin(),elapsed.end());
    Summary summary;
    summary.minimum = elapsed.front();
    summary.p50 = elapsed[static_cast<std::size_t>(std::ceil(0.50*samples))-1];
    summary.p95 = elapsed[static_cast<std::size_t>(std::ceil(0.95*samples))-1];
    summary.mean = std::accumulate(elapsed.begin(),elapsed.end(),0.0)/samples;
    const auto minmax = std::minmax_element(counts.begin(),counts.end());
    summary.codes_min = *minmax.first; summary.codes_max = *minmax.second;
    summary.codes_mean = std::accumulate(counts.begin(),counts.end(),0.0)/samples;
    summary.checksum = guard;
    return summary;
}

int number_arg(std::string_view text, std::string_view prefix, int current, int low, int high) {
    if (text.substr(0,prefix.size()) != prefix) return current;
    const auto value = std::stoi(std::string(text.substr(prefix.size())));
    if (value < low || value > high) throw std::invalid_argument("argomento fuori intervallo");
    return value;
}

} // namespace

int main(int argc, char** argv) {
    try {
        int samples = 30, warmup = 6;
        for (int i = 1; i < argc; ++i) {
            const std::string_view arg(argv[i]);
            if (arg.substr(0,10) == "--samples=") samples = number_arg(arg,"--samples=",samples,10,1000);
            else if (arg.substr(0,9) == "--warmup=") warmup = number_arg(arg,"--warmup=",warmup,0,100);
            else throw std::invalid_argument("uso: miraocr_benchmark [--samples=30] [--warmup=6]");
        }
        const auto stamp = timestamp_local();
        std::cout << "# miraOCR benchmark; timestamp=" << stamp
                  << "; samples=" << samples << "; warmup=" << warmup
                  << "; threads=" << std::thread::hardware_concurrency()
                  << "; clock=steady_clock; fixtures=deterministic_gray8\n";
        std::cout << "timestamp,scenario,mode,width,height,placed_codes,samples,warmup,min_ms,p50_ms,p95_ms,mean_ms,codes_min,codes_max,codes_mean,checksum\n";
        std::cout << std::fixed << std::setprecision(3);
        auto cases = make_scenarios();
        miraOCR::Scanner scanner;
        std::uint64_t total_checksum = 0;
        bool mismatch = false;
        const auto emit = [&](const Scenario& scenario, const char* mode, const Summary& s) {
            total_checksum = total_checksum*1099511628211ull + s.checksum;
            std::cout << stamp << ',' << scenario.name << ',' << mode
                      << ',' << scenario.image.width << ',' << scenario.image.height
                      << ',' << scenario.expected_codes << ',' << samples << ',' << warmup
                      << ',' << s.minimum << ',' << s.p50 << ',' << s.p95 << ',' << s.mean
                      << ',' << s.codes_min << ',' << s.codes_max << ',' << s.codes_mean
                      << ',' << s.checksum << '\n';
            std::cout.flush();
        };
        for (const auto& scenario : cases) {
            for (int mode = 0; mode < 2; ++mode) {
                miraOCR::ScanOptions options;
                options.engine = miraOCR::Engine::MultiFormat;
                options.mode = mode == 0 ? miraOCR::Mode::Single : miraOCR::Mode::AugmentedReality;
                options.max_codes = 16;
                miraOCR::ArSession session;
                std::int64_t tick = 100000;
                auto call = [&](int) {
                    tick += 33;
                    return mode == 0 ? scanner.scan(scenario.image.frame(),options)
                                     : session.process(scenario.image.frame(),tick,options);
                };
                const auto s = measure(call,warmup,samples);
                const int minimum_expected = mode == 0 ? std::min(1,scenario.expected_codes) : scenario.expected_codes;
                if (s.codes_min < minimum_expected) mismatch = true;
                emit(scenario,mode == 0 ? "single" : "ar",s);
            }
            if (scenario.name == "roi_ean_single") {
                miraOCR::ScanOptions options;
                options.engine = miraOCR::Engine::NativeEan;
                options.mode = miraOCR::Mode::Single;
                const auto s = measure([&](int) { return scanner.scan(scenario.image.frame(),options); },
                                       warmup,samples);
                if (s.codes_min < 1) mismatch = true;
                emit(scenario,"native_ean",s);
            }
            if (scenario.image.width != 640 && scenario.image.width != 1280) continue;
            const auto* gray = scenario.image.pixels.data();
            const int width = scenario.image.width, height = scenario.image.height;
            const auto linear = measure([&](int) {
                return miraOCR::detail::scan_linear(gray,width,height,width,64);
            },warmup,samples);
            emit(scenario,"linear_core",linear);

            const auto qr_detect = measure([&](int) {
                return miraOCR::detail::find_qr_candidates(gray,width,height,width,48);
            },warmup,samples);
            emit(scenario,"qr_detect_core",qr_detect);

            const auto candidates = miraOCR::detail::find_qr_candidates(gray,width,height,width,48);
            const auto qr_decode = measure([&](int) {
                std::vector<miraOCR::detail::QrPayload> decoded;
                for (const auto& candidate : candidates) {
                    miraOCR::detail::QrPayload payload;
                    if (miraOCR::detail::decode_qr_modules(candidate.modules,candidate.side,payload))
                        decoded.push_back(std::move(payload));
                }
                return decoded;
            },warmup,samples);
            emit(scenario,"qr_decode_core",qr_decode);
        }
        std::cerr << "checksum_complessivo=" << total_checksum << '\n';
        if (mismatch) {
            std::cerr << "ATTENZIONE: almeno uno scenario ha riconosciuto meno codici del previsto\n";
            return 3;
        }
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Benchmark non eseguito: " << e.what() << '\n';
        return 2;
    }
}
