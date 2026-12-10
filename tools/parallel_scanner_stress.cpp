#include "../miraOCR.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <exception>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

constexpr std::array<std::string_view, 10> EAN_L = {
    "0001101", "0011001", "0010011", "0111101", "0100011",
    "0110001", "0101111", "0111011", "0110111", "0001011"
};
constexpr std::array<std::string_view, 10> EAN_G = {
    "0100111", "0110011", "0011011", "0100001", "0011101",
    "0111001", "0000101", "0010001", "0001001", "0010111"
};
constexpr std::array<std::string_view, 10> EAN_R = {
    "1110010", "1100110", "1101100", "1000010", "1011100",
    "1001110", "1010000", "1000100", "1001000", "1110100"
};
constexpr std::array<std::string_view, 10> EAN13_PARITY = {
    "LLLLLL", "LLGLGG", "LLGGLG", "LLGGGL", "LGLLGG",
    "LGGLLG", "LGGGLL", "LGLGLG", "LGLGGL", "LGGLGL"
};
// QR Model 2 v1/M; payload OCRCPP-QR-TEST. Same deterministic symbol as benchmark.cpp.
constexpr std::array<std::string_view, 21> QR = {
    "111111101100001111111", "100000101101101000001", "101110101111001011101",
    "101110100111001011101", "101110101110101011101", "100000100011101000001",
    "111111101010101111111", "000000000001100000000", "100111111110110010111",
    "010100001110111000001", "001110100110001110111", "001010011101011011000",
    "001111101100000100101", "000000001111101011111", "111111101100110001000",
    "100000101011101010110", "101110101011100010111", "101110101011110100000",
    "101110100110011010011", "100000100000011010010", "111111101101010101010"
};

std::string ean13(std::string_view digits) {
    if (digits.size() != 13) throw std::invalid_argument("EAN-13 fixture length");
    std::string bits = "101";
    const auto parity = EAN13_PARITY[static_cast<std::size_t>(digits[0] - '0')];
    for (int i = 1; i < 7; ++i) {
        const auto digit = static_cast<std::size_t>(digits[static_cast<std::size_t>(i)] - '0');
        bits += parity[static_cast<std::size_t>(i - 1)] == 'L' ? EAN_L[digit] : EAN_G[digit];
    }
    bits += "01010";
    for (int i = 7; i < 13; ++i)
        bits += EAN_R[static_cast<std::size_t>(digits[static_cast<std::size_t>(i)] - '0')];
    return bits + "101";
}

std::string ean8(std::string_view digits) {
    if (digits.size() != 8) throw std::invalid_argument("EAN-8 fixture length");
    std::string bits = "101";
    for (int i = 0; i < 4; ++i)
        bits += EAN_L[static_cast<std::size_t>(digits[static_cast<std::size_t>(i)] - '0')];
    bits += "01010";
    for (int i = 4; i < 8; ++i)
        bits += EAN_R[static_cast<std::size_t>(digits[static_cast<std::size_t>(i)] - '0')];
    return bits + "101";
}

struct Image {
    int width, height;
    std::vector<std::uint8_t> pixels;

    Image(int w, int h) : width(w), height(h), pixels(static_cast<std::size_t>(w) * h) {
        for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
            const int noise = ((x * 17 + y * 31 + ((x * y) % 29)) % 7) - 3;
            pixels[static_cast<std::size_t>(y) * w + x] =
                static_cast<std::uint8_t>(std::clamp(210 + x / 80 - y / 120 + noise, 0, 255));
        }
    }

    void rect(int x, int y, int w, int h, std::uint8_t gray) {
        if (x < 0 || y < 0 || x + w > width || y + h > height)
            throw std::invalid_argument("fixture outside image");
        for (int yy = y; yy < y + h; ++yy)
            for (int xx = x; xx < x + w; ++xx)
                pixels[static_cast<std::size_t>(yy) * width + xx] = gray;
    }

    void linear(int x, int y, int module, int bar_height, std::string_view bits) {
        const int quiet = 12 * module;
        rect(x - quiet, y - 12, static_cast<int>(bits.size()) * module + 2 * quiet,
             bar_height + 24, 242);
        for (std::size_t i = 0; i < bits.size(); ++i)
            if (bits[i] == '1') rect(x + static_cast<int>(i) * module, y, module, bar_height, 24);
    }

    void qr(int x, int y, int module) {
        const int quiet = 4 * module;
        rect(x - quiet, y - quiet, 21 * module + 2 * quiet, 21 * module + 2 * quiet, 245);
        for (int row = 0; row < 21; ++row)
            for (int col = 0; col < 21; ++col)
                if (QR[static_cast<std::size_t>(row)][static_cast<std::size_t>(col)] == '1')
                    rect(x + col * module, y + row * module, module, module, 20);
    }
};

struct Case {
    std::string name;
    Image image;
    miraOCR::Mode mode;
    std::vector<std::string> expected;
};

std::vector<Case> make_cases() {
    std::vector<Case> cases;
    Image ean(512, 192);
    ean.linear(96, 56, 3, 80, ean13("5901234123457"));
    cases.push_back({"ean", std::move(ean), miraOCR::Mode::Single,
                     {"ean_13:5901234123457"}});

    Image qr(256, 256);
    qr.qr(44, 44, 8);
    cases.push_back({"qr", std::move(qr), miraOCR::Mode::Single,
                     {"qr_code:OCRCPP-QR-TEST"}});

    Image mixed(640, 360);
    mixed.linear(50, 38, 2, 80, ean13("5901234123457"));
    mixed.linear(340, 42, 3, 75, ean8("48512343"));
    mixed.qr(65, 180, 6);
    cases.push_back({"mixed", std::move(mixed), miraOCR::Mode::AugmentedReality,
                     {"ean_13:5901234123457", "ean_8:48512343", "qr_code:OCRCPP-QR-TEST"}});

    cases.push_back({"empty", Image(640, 360), miraOCR::Mode::AugmentedReality, {}});
    for (auto& sample : cases) std::sort(sample.expected.begin(), sample.expected.end());
    return cases;
}

std::vector<std::string> keys(const std::vector<miraOCR::Code>& codes) {
    std::vector<std::string> result;
    result.reserve(codes.size());
    for (const auto& code : codes) result.push_back(code.format + ':' + code.text);
    std::sort(result.begin(), result.end());
    return result;
}

std::string join(const std::vector<std::string>& values) {
    std::string result;
    for (const auto& value : values) {
        if (!result.empty()) result += '|';
        result += value;
    }
    return result;
}

double percentile(std::vector<double> samples, double quantile) {
    std::sort(samples.begin(), samples.end());
    return samples[static_cast<std::size_t>(std::ceil(quantile * samples.size())) - 1];
}

struct WorkerResult {
    std::array<std::vector<double>, 4> timings;
    int scans = 0;
    int invalid_rejected = 0;
    std::string error;
};

} // namespace

int main(int argc, char** argv) {
    try {
        constexpr int thread_count = 8;
        int iterations = 120;
        if (argc > 2) throw std::invalid_argument("usage: parallel_scanner_stress [iterations>=100]");
        if (argc == 2) {
            iterations = std::stoi(argv[1]);
            if (iterations < 100) throw std::invalid_argument("at least 100 iterations required");
        }

        const auto cases = make_cases();
        const miraOCR::Scanner scanner; // One instance is intentionally shared by all eight callers.
        for (const auto& sample : cases) {
            // Leave the AR worker pool uninitialized until the threads race into scan().
            if (sample.mode == miraOCR::Mode::AugmentedReality) continue;
            miraOCR::ScanOptions options;
            options.mode = sample.mode;
            const miraOCR::Frame frame{sample.image.pixels.data(), sample.image.width,
                                     sample.image.height, sample.image.width,
                                     miraOCR::PixelFormat::Gray8};
            const auto actual = keys(scanner.scan(frame, options));
            if (actual != sample.expected) {
                std::cerr << "warmup mismatch " << sample.name << ": expected="
                          << join(sample.expected) << " actual=" << join(actual) << '\n';
                return 2;
            }
        }

        std::atomic<int> ready{0};
        std::atomic<bool> go{false};
        std::array<WorkerResult, thread_count> results;
        std::array<std::thread, thread_count> threads;
        const auto wall_start = std::chrono::steady_clock::now();
        for (int t = 0; t < thread_count; ++t) {
            threads[static_cast<std::size_t>(t)] = std::thread([&, t] {
                auto& result = results[static_cast<std::size_t>(t)];
                try {
                    ++ready;
                    while (!go.load(std::memory_order_acquire)) std::this_thread::yield();
                    for (int i = 0; i < iterations; ++i) {
                        const std::size_t index = static_cast<std::size_t>((t + i) % cases.size());
                        const auto& sample = cases[index];
                        // This allocation is private to the call and is destroyed on every iteration.
                        auto pixels = sample.image.pixels;
                        const miraOCR::Frame frame{pixels.data(), sample.image.width,
                                                 sample.image.height, sample.image.width,
                                                 miraOCR::PixelFormat::Gray8};
                        miraOCR::ScanOptions options;
                        options.mode = sample.mode;
                        const auto start = std::chrono::steady_clock::now();
                        const auto decoded = scanner.scan(frame, options);
                        const auto stop = std::chrono::steady_clock::now();
                        std::fill(pixels.begin(), pixels.end(), 0xA5);
                        const auto actual = keys(decoded); // Returned text must own its storage.
                        if (actual != sample.expected) {
                            result.error = "thread=" + std::to_string(t) + " iteration=" +
                                std::to_string(i) + " case=" + sample.name + " expected=" +
                                join(sample.expected) + " actual=" + join(actual);
                            return;
                        }
                        result.timings[index].push_back(
                            std::chrono::duration<double, std::milli>(stop - start).count());
                        ++result.scans;

                        if (i % 11 == 0) {
                            auto invalid = frame;
                            invalid.data = nullptr;
                            try {
                                (void)scanner.scan(invalid, options);
                                result.error = "invalid frame accepted by thread=" + std::to_string(t);
                                return;
                            } catch (const std::invalid_argument&) {
                                ++result.invalid_rejected;
                            }
                        }
                    }
                } catch (const std::exception& e) {
                    result.error = "thread=" + std::to_string(t) + " exception=" + e.what();
                } catch (...) {
                    result.error = "thread=" + std::to_string(t) + " unknown exception";
                }
            });
        }
        while (ready.load(std::memory_order_acquire) != thread_count) std::this_thread::yield();
        go.store(true, std::memory_order_release);
        for (auto& thread : threads) thread.join();
        const auto wall_end = std::chrono::steady_clock::now();

        int scans = 0, rejected = 0;
        bool failed = false;
        for (const auto& result : results) {
            scans += result.scans;
            rejected += result.invalid_rejected;
            if (!result.error.empty()) {
                std::cerr << result.error << '\n';
                failed = true;
            }
        }
        std::cout << "# parallel scanner stress; threads=" << thread_count
                  << "; iterations_per_thread=" << iterations
                  << "; contention_p95_ms_is_not_single_thread_latency\n";
        std::cout << "case,scans,p50_ms,p95_ms,max_ms\n";
        std::cout << std::fixed << std::setprecision(3);
        for (std::size_t index = 0; index < cases.size(); ++index) {
            std::vector<double> samples;
            for (const auto& result : results)
                samples.insert(samples.end(), result.timings[index].begin(), result.timings[index].end());
            if (samples.empty()) { failed = true; continue; }
            std::cout << cases[index].name << ',' << samples.size() << ','
                      << percentile(samples, 0.50) << ',' << percentile(samples, 0.95)
                      << ',' << *std::max_element(samples.begin(), samples.end()) << '\n';
        }
        std::cout << "summary,scans=" << scans << ",invalid_rejected=" << rejected
                  << ",wall_ms=" << std::chrono::duration<double, std::milli>(wall_end - wall_start).count()
                  << ",status=" << (failed || scans != thread_count * iterations ? "FAIL" : "PASS") << '\n';
        return failed || scans != thread_count * iterations ? 1 : 0;
    } catch (const std::exception& e) {
        std::cerr << "parallel stress setup failed: " << e.what() << '\n';
        return 2;
    }
}
