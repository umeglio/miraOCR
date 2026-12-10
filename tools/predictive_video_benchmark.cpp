// Benchmark di frame video DISTINTI: nessuna cache di immagini o codici.
// Riproduzione: g++ -std=c++17 -O3 -DNDEBUG -I . tools/predictive_video_benchmark.cpp
//               build/libmiraOCR.a -static -o build/miraocr_predictive_video_benchmark.exe
#define main miraocr_reference_benchmark_main
#include "benchmark.cpp"
#undef main

#include <chrono>
#include <cstdint>
#include <iostream>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr int kFrameCount = 120;
constexpr int kInFrame = 40;
constexpr int kQrGoneFrame = 80;

std::vector<Image> video_frames() {
    std::vector<Image> frames;
    frames.reserve(kFrameCount);
    for (int i = 0; i < kFrameCount; ++i) {
        Image frame(1280,720);
        const int movement = (i%20)*2;
        frame.linear(110+movement,120+(i%6)*2,4,130,ean13("5901234123457"));
        if (i < kQrGoneFrame)
            frame.qr(960-movement,390+(i%5)*2,8);
        if (i >= kInFrame)
            frame.linear(140+movement,470+(i%5)*2,4,90,code128_b_ab());
        frames.push_back(std::move(frame));
    }
    return frames;
}

std::vector<std::string> keys(const std::vector<miraOCR::Code>& codes) {
    std::vector<std::string> result;
    result.reserve(codes.size());
    for (const auto& code : codes) result.push_back(code.format+":"+code.text);
    std::sort(result.begin(),result.end());
    return result;
}

std::uint64_t frame_hash(const Image& image) {
    std::uint64_t value=1469598103934665603ull;
    // Hash ogni pixel una volta, FUORI dalla finestra cronometrata.
    for (const auto pixel:image.pixels) { value^=pixel; value*=1099511628211ull; }
    return value;
}

struct Stats {
    std::vector<double> ms;
    std::uint64_t checksum=0;
    int accurate=0, full_scans=0, roi_scans=0;
    int first_new_code_frame=-1;
    int first_mismatch_frame=-1;
};

void add_checksum(Stats& stat,const std::vector<miraOCR::Code>& codes) {
    stat.checksum=(stat.checksum^code_checksum(codes))*1099511628211ull;
}

void measure_full(const std::vector<Image>& frames,Stats& stats,int rounds,int warmup) {
    miraOCR::ScanOptions options;
    options.mode=miraOCR::Mode::AugmentedReality;
    options.max_codes=16;
    for(int round=0;round<warmup+rounds;++round) {
        miraOCR::ArSession session;
        for(int i=0;i<kFrameCount;++i) {
            const auto start=std::chrono::steady_clock::now();
            const auto tracks=session.process(frames[static_cast<std::size_t>(i)].frame(),100000+i*33,options);
            const auto stop=std::chrono::steady_clock::now();
            if(round>=warmup) {
                stats.ms.push_back(std::chrono::duration<double,std::milli>(stop-start).count());
                add_checksum(stats,tracks);
                ++stats.full_scans;
            }
        }
    }
}

void measure_predictive(const std::vector<Image>& frames,
                        const std::vector<std::vector<std::string>>& expected,
                        Stats& stats,int rounds,int warmup) {
    miraOCR::ScanOptions options;
    options.max_codes=16;
    for(int round=0;round<warmup+rounds;++round) {
        miraOCR::PredictiveArSession session(2,1500,8);
        for(int i=0;i<kFrameCount;++i) {
            const auto start=std::chrono::steady_clock::now();
            const auto result=session.process(frames[static_cast<std::size_t>(i)].frame(),100000+i*33,options);
            const auto stop=std::chrono::steady_clock::now();
            if(round>=warmup) {
                stats.ms.push_back(std::chrono::duration<double,std::milli>(stop-start).count());
                add_checksum(stats,result.detections);
                stats.full_scans+=result.full_scan;
                stats.roi_scans+=!result.full_scan;
                const bool accurate=keys(result.detections)==expected[static_cast<std::size_t>(i)];
                stats.accurate+=accurate;
                if(!accurate && stats.first_mismatch_frame<0) stats.first_mismatch_frame=i;
                if(i>=kInFrame && stats.first_new_code_frame<0 &&
                   std::any_of(result.detections.begin(),result.detections.end(),[](const auto& code) {
                       return code.format=="code_128" && code.text=="AB";
                   })) stats.first_new_code_frame=i;
            }
        }
    }
}

void output(std::string_view name,Stats& stats,int rounds) {
    std::sort(stats.ms.begin(),stats.ms.end());
    const auto n=stats.ms.size();
    const auto percentile=[&](double p) { return stats.ms[static_cast<std::size_t>(std::ceil(p*n))-1]; };
    const double mean=std::accumulate(stats.ms.begin(),stats.ms.end(),0.0)/n;
    std::cout << name << ',' << rounds << ',' << n << ',' << std::fixed << std::setprecision(6)
              << stats.ms.front() << ',' << percentile(0.50) << ',' << percentile(0.95)
              << ',' << mean << ',' << stats.accurate << ',' << stats.full_scans << ','
              << stats.roi_scans << ',' << stats.first_new_code_frame << ','
              << stats.first_mismatch_frame << ',' << stats.checksum << '\n';
}

} // namespace

int main(int argc,char** argv) {
    try {
        int rounds=8,warmup=2;
        for(int i=1;i<argc;++i) {
            const std::string_view arg(argv[i]);
            if(arg.substr(0,9)=="--rounds=") rounds=number_arg(arg,"--rounds=",rounds,1,100);
            else if(arg.substr(0,9)=="--warmup=") warmup=number_arg(arg,"--warmup=",warmup,0,20);
            else throw std::invalid_argument("uso: --rounds=N --warmup=N");
        }
        auto frames=video_frames();
        std::set<std::uint64_t> unique;
        for(const auto& frame:frames) unique.insert(frame_hash(frame));
        if(unique.size()!=frames.size()) throw std::runtime_error("la sequenza contiene frame identici");
        miraOCR::Scanner scanner;
        miraOCR::ScanOptions options;
        options.mode=miraOCR::Mode::AugmentedReality;
        std::vector<std::vector<std::string>> expected;
        expected.reserve(frames.size());
        for(int i=0;i<kFrameCount;++i) {
            auto codes=keys(scanner.scan(frames[static_cast<std::size_t>(i)].frame(),options));
            std::vector<std::string> wanted={"ean_13:5901234123457"};
            if(i<kQrGoneFrame) wanted.push_back("qr_code:OCRCPP-QR-TEST");
            if(i>=kInFrame) wanted.push_back("code_128:AB");
            std::sort(wanted.begin(),wanted.end());
            if(codes!=wanted)
                throw std::runtime_error("fixture full-scan invalida al frame "+std::to_string(i)+
                                         ": letti "+std::to_string(codes.size())+
                                         " attesi "+std::to_string(wanted.size()));
            expected.push_back(std::move(codes));
        }
        Stats full,predicted;
        full.accurate=-1; // ArSession restituisce tracks; non fingere detection correnti.
        for(int round=0;round<warmup+rounds;++round) {
            const bool timed=round>=warmup;
            const auto run_full=[&] { measure_full(frames,full,timed?1:0,timed?0:1); };
            const auto run_predictive=[&] {
                measure_predictive(frames,expected,predicted,timed?1:0,timed?0:1);
            };
            if(round%2==0) { run_full(); run_predictive(); }
            else { run_predictive(); run_full(); }
        }
        std::cout << "# miraOCR video; timestamp=" << timestamp_local()
                  << "; gray8=1280x720; distinct_frames=" << unique.size()
                  << "; sequence=EAN+QR|+Code128@40|QR gone@80"
                  << "; rounds=" << rounds << "; warmup_rounds=" << warmup
                  << "; order=ABBA_by_round"
                  << "; timing=public_process_call; quality=pred.detections_vs_full_scanner_not_tracks"
                  << "; no_image_result_cache\n";
        std::cout << "engine,rounds,samples,min_ms,p50_ms,p95_ms,mean_ms,accurate_detections,full_scans,roi_scans,first_new_code_frame,first_mismatch_frame,checksum\n";
        output("ArSession_full",full,rounds);
        output("PredictiveArSession",predicted,rounds);
        if(predicted.accurate != rounds*kFrameCount ||
           predicted.first_new_code_frame != kInFrame) {
            std::cerr << "La sessione predittiva ha perso codici correnti o ritardato il nuovo Code128\n";
            return 3;
        }
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Benchmark video non eseguito: " << e.what() << '\n';
        return 2;
    }
}
