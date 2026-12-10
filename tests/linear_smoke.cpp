#include "internal/linear_native.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr std::array<std::string_view,10> L = {
    "0001101","0011001","0010011","0111101","0100011",
    "0110001","0101111","0111011","0110111","0001011"
};
constexpr std::array<std::string_view,10> G = {
    "0100111","0110011","0011011","0100001","0011101",
    "0111001","0000101","0010001","0001001","0010111"
};
constexpr std::array<std::string_view,10> R = {
    "1110010","1100110","1101100","1000010","1011100",
    "1001110","1010000","1000100","1001000","1110100"
};

std::string ean13(std::string_view value) {
    constexpr std::array<std::string_view,10> parity_table = {
        "LLLLLL","LLGLGG","LLGGLG","LLGGGL","LGLLGG",
        "LGGLLG","LGGGLL","LGLGLG","LGLGGL","LGGLGL"
    };
    const std::string_view parity = parity_table[value[0]-'0'];
    std::string bits="101";
    for (size_t i=1;i<7;++i) bits += parity[i-1]=='L' ? L[value[i]-'0'] : G[value[i]-'0'];
    bits += "01010";
    for (size_t i=7;i<13;++i) bits += R[value[i]-'0'];
    bits += "101";
    return bits;
}

std::string ean8(std::string_view value) {
    std::string bits="101";
    for (size_t i=0;i<4;++i) bits += L[value[i]-'0'];
    bits += "01010";
    for (size_t i=4;i<8;++i) bits += R[value[i]-'0'];
    bits += "101";
    return bits;
}

std::string upce() {
    const std::string digits="425261";
    const std::string parity="GLGGLL"; // UPC-E 0-425261-4
    std::string bits="101";
    for (size_t i=0;i<6;++i) bits += parity[i]=='L' ? L[digits[i]-'0'] : G[digits[i]-'0'];
    bits += "010101";
    return bits;
}

std::string code128() {
    // Code B: Start 104, A=33, B=34, checksum 102, Stop 106.
    const std::array<std::string_view,5> patterns = {"211214","111323","131123","411131","2331112"};
    std::string bits;
    for (const auto pattern: patterns) {
        for (size_t i=0;i<pattern.size();++i)
            bits.append(static_cast<size_t>(pattern[i]-'0'), i%2 ? '0' : '1');
    }
    return bits;
}

std::string code128c() {
    // Code C: Start 105, 12, 34, 56, checksum 44, Stop 106.
    const std::array<std::string_view,6> patterns = {
        "211232","112232","131123","331121","132131","2331112"
    };
    std::string bits;
    for (const auto pattern: patterns)
        for (size_t i=0;i<pattern.size();++i)
            bits.append(static_cast<size_t>(pattern[i]-'0'), i%2 ? '0' : '1');
    return bits;
}

std::string code128c_dense() {
    std::array<int,12> symbols = {105,10,20,30,40,50,60,70,80,90,0,106};
    int checksum = symbols.front();
    for (size_t i=1;i<10;++i) checksum += symbols[i]*static_cast<int>(i);
    symbols[10] = checksum%103;
    std::string bits;
    for (const int symbol: symbols) {
        const char* pattern = miraOCR::detail::linear_detail::kCode128[symbol];
        for (size_t i=0;pattern[i];++i)
            bits.append(static_cast<size_t>(pattern[i]-'0'), i%2 ? '0' : '1');
    }
    return bits;
}

std::string code39() {
    const std::array<std::string_view,4> patterns = {
        "nwnnwnwnn","wnnnnwnnw","nnwnnwnnw","nwnnwnwnn"
    }; // *AB*
    std::string bits;
    for (const auto pattern: patterns) {
        for (size_t i=0;i<pattern.size();++i)
            bits.append(pattern[i]=='w' ? 3 : 1, i%2 ? '0' : '1');
        bits.push_back('0');
    }
    return bits;
}

void draw(std::vector<std::uint8_t>& image, int width, int height,
          int x, int y, int module, int bar_height, std::string_view bits) {
    if (x + static_cast<int>(bits.size())*module > width || y+bar_height > height)
        throw std::runtime_error("test image too small");
    for (size_t i=0;i<bits.size();++i) if (bits[i]=='1')
        for (int dy=0;dy<bar_height;++dy) for (int dx=0;dx<module;++dx)
            image[static_cast<size_t>(y+dy)*width+x+static_cast<int>(i)*module+dx]=0;
}

bool contains(const std::vector<miraOCR::detail::LinearHit>& hits,
              std::string_view format, std::string_view text) {
    return std::any_of(hits.begin(),hits.end(),[&](const auto& h) {
        return h.format==format && h.text==text;
    });
}

} // namespace

int main() {
    constexpr int width=1100,height=360;
    std::vector<std::uint8_t> image(static_cast<size_t>(width)*height,255);
    draw(image,width,height,40,20,3,75,ean13("5901234123457"));
    draw(image,width,height,640,20,3,75,ean8("48512343"));
    draw(image,width,height,40,145,3,75,code128());
    draw(image,width,height,640,145,3,75,upce());
    draw(image,width,height,40,260,3,75,code39());
    draw(image,width,height,640,260,3,75,ean13("0456314319671"));
    const auto hits = miraOCR::detail::scan_linear(image.data(),width,height,width,16);
    if (!miraOCR::detail::may_have_linear_code(image.data(),width,height,width)) return 20;
    for (const auto& h:hits) std::cerr << h.format << ' ' << h.text << " @ " << h.x << ',' << h.y << '\n';
    if (!contains(hits,"ean_13","5901234123457") ||
        !contains(hits,"ean_8","48512343") ||
        !contains(hits,"upc_e","04252614") ||
        !contains(hits,"upc_a","456314319671") ||
        !contains(hits,"code_128","AB") ||
        !contains(hits,"code_39","AB")) return 1;

    // Lo stesso contenuto in due punti distinti non deve essere deduplicato.
    std::fill(image.begin(),image.end(),255);
    draw(image,width,height,40,20,3,75,ean8("48512343"));
    draw(image,width,height,640,145,3,75,ean8("48512343"));
    const auto repeated=miraOCR::detail::scan_linear(image.data(),width,height,width,16);
    const auto count=std::count_if(repeated.begin(),repeated.end(),[](const auto& h) {
        return h.format=="ean_8" && h.text=="48512343";
    });
    if (count != 2) return 2;

    constexpr int cw=360,ch=120;
    std::vector<std::uint8_t> code_c(static_cast<size_t>(cw)*ch,255);
    draw(code_c,cw,ch,40,20,3,80,code128c());
    if (!contains(miraOCR::detail::scan_linear(code_c.data(),cw,ch,cw,4),
                  "code_128","123456")) return 3;

    // Regressioni su simboli a modulo singolo: posizione fuori centro,
    // presenza di un altro codice e inclinazione di un pixel per riga.
    constexpr int tw=640,th=360;
    std::vector<std::uint8_t> thin(static_cast<size_t>(tw)*th,255);
    const auto dense = code128c_dense();
    draw(thin,tw,th,40,110,1,40,dense);
    if (!contains(miraOCR::detail::scan_linear(thin.data(),tw,th,tw,4),
                  "code_128","102030405060708090")) return 25;
    draw(thin,tw,th,400,20,3,40,ean8("48512343"));
    const auto mixed_thin = miraOCR::detail::scan_linear(thin.data(),tw,th,tw,16);
    if (!contains(mixed_thin,"code_128","102030405060708090") ||
        !contains(mixed_thin,"ean_8","48512343")) return 26;
    std::fill(thin.begin(),thin.end(),255);
    for (int dy=0;dy<40;++dy)
        draw(thin,tw,th,40+dy,20+dy,1,1,dense);
    if (!contains(miraOCR::detail::scan_linear(thin.data(),tw,th,tw,4),
                  "code_128","102030405060708090")) return 27;
    std::fill(thin.begin(),thin.end(),255);
    draw(thin,tw,th,40,20,1,40,code128());
    if (!contains(miraOCR::detail::scan_linear(thin.data(),tw,th,tw,4),
                  "code_128","AB")) return 28;
    std::fill(thin.begin(),thin.end(),255);
    draw(thin,tw,th,40,20,1,40,code39());
    if (!contains(miraOCR::detail::scan_linear(thin.data(),tw,th,tw,4),
                  "code_39","AB")) return 29;
    for (auto& pixel:thin) pixel = pixel == 0 ? 130 : 152;
    if (!contains(miraOCR::detail::scan_linear(thin.data(),tw,th,tw,4),
                  "code_39","AB")) return 30;
    std::fill(thin.begin(),thin.end(),255);
    draw(thin,tw,th,40,110,1,40,ean8("48512343"));
    if (!contains(miraOCR::detail::scan_linear(thin.data(),tw,th,tw,4),
                  "ean_8","48512343")) return 31;

    // Immagine ruotata di 90 gradi: il decoder scansiona anche colonne.
    constexpr int sw=330,sh=120;
    std::vector<std::uint8_t> source(static_cast<size_t>(sw)*sh,255);
    draw(source,sw,sh,40,20,3,80,ean8("48512343"));
    std::vector<std::uint8_t> rotated(static_cast<size_t>(sw)*sh,255);
    for (int sy=0;sy<sh;++sy) for (int sx=0;sx<sw;++sx)
        rotated[static_cast<size_t>(sx)*sh+(sh-1-sy)] = source[static_cast<size_t>(sy)*sw+sx];
    if (!contains(miraOCR::detail::scan_linear(rotated.data(),sh,sw,sh,4),
                  "ean_8","48512343")) return 4;
    if (!contains(miraOCR::detail::scan_linear(rotated.data(),sh,sw,sh,1),
                  "ean_8","48512343")) return 8; // stop dopo primo valido

    std::fill(source.begin(),source.end(),255);
    draw(source,sw,sh,40,20,3,80,code128());
    std::fill(rotated.begin(),rotated.end(),255);
    for (int sy=0;sy<sh;++sy) for (int sx=0;sx<sw;++sx)
        rotated[static_cast<size_t>(sx)*sh+(sh-1-sy)] = source[static_cast<size_t>(sy)*sw+sx];
    if (!contains(miraOCR::detail::scan_linear(rotated.data(),sh,sw,sh,1),
                  "code_128","AB")) return 9;
    if (!miraOCR::detail::may_have_linear_code(rotated.data(),sh,sw,sh)) return 21;
    if (miraOCR::detail::possible_ean_on_fast_rows(rotated.data(),sh,sw,sh)) return 11;
    if (!miraOCR::detail::predict_vertical_first(rotated.data(),sh,sw,sh)) return 14;
    std::vector<std::uint8_t> rotated_ccw(static_cast<size_t>(sw)*sh,255);
    std::vector<std::uint8_t> rotated_180(static_cast<size_t>(sw)*sh,255);
    for (int sy=0;sy<sh;++sy) for (int sx=0;sx<sw;++sx) {
        const auto pixel=source[static_cast<size_t>(sy)*sw+sx];
        rotated_ccw[static_cast<size_t>(sw-1-sx)*sh+sy]=pixel;
        rotated_180[static_cast<size_t>(sh-1-sy)*sw+(sw-1-sx)]=pixel;
    }
    if (!contains(miraOCR::detail::scan_linear(rotated_ccw.data(),sh,sw,sh,1),
                  "code_128","AB")) return 17;
    if (!contains(miraOCR::detail::scan_linear(rotated_180.data(),sw,sh,sw,1),
                  "code_128","AB")) return 18;

    std::vector<std::uint8_t> ean_top(640u*360u,255);
    draw(ean_top,640,360,100,15,2,45,ean13("5901234123457"));
    if (!contains(miraOCR::detail::scan_linear(ean_top.data(),640,360,640,1),
                  "ean_13","5901234123457")) return 10;
    if (!miraOCR::detail::may_have_linear_code(ean_top.data(),640,360,640)) return 22;
    if (miraOCR::detail::possible_ean_on_fast_rows(ean_top.data(),640,360,640)) return 12;
    if (miraOCR::detail::predict_vertical_first(ean_top.data(),640,360,640)) return 15;
    std::vector<std::uint8_t> mixed_orientation=ean_top;
    for (int y=0;y<sw;++y) for (int x=0;x<sh;++x)
        mixed_orientation[static_cast<size_t>(y+15)*640+x+320]=rotated[static_cast<size_t>(y)*sh+x];
    const auto mixed=miraOCR::detail::scan_linear(mixed_orientation.data(),640,360,640,16);
    if (!contains(mixed,"ean_13","5901234123457") ||
        !contains(mixed,"code_128","AB")) return 19;
    std::vector<std::uint8_t> ean_center(640u*360u,255);
    draw(ean_center,640,360,100,105,2,90,ean13("5901234123457"));
    if (!miraOCR::detail::possible_ean_on_fast_rows(ean_center.data(),640,360,640)) return 13;
    if (miraOCR::detail::predict_vertical_first(ean_center.data(),640,360,640)) return 16;

    std::fill(source.begin(),source.end(),255);
    draw(source,sw,sh,40,20,3,80,ean8("48512344")); // check digit errato
    if (contains(miraOCR::detail::scan_linear(source.data(),sw,sh,sw,4),
                 "ean_8","48512344")) return 5;

    std::fill(source.begin(),source.end(),152);
    draw(source,sw,sh,40,20,3,80,ean8("48512343"));
    for (auto& pixel:source) if (pixel==0) pixel=130;
    if (!contains(miraOCR::detail::scan_linear(source.data(),sw,sh,sw,4),
                  "ean_8","48512343")) return 6; // fallback basso contrasto
    if (!miraOCR::detail::may_have_linear_code(source.data(),sw,sh,sw)) return 23;

    std::vector<std::uint8_t> noisy_empty(1280u*720u);
    for (int y=0;y<720;++y) for (int x=0;x<1280;++x) {
        const int noise=((x*17+y*31+((x*y)%29))%7)-3;
        noisy_empty[static_cast<std::size_t>(y)*1280+x]=
            static_cast<std::uint8_t>(210+x/80-y/120+noise);
    }
    if (miraOCR::detail::may_have_linear_code(noisy_empty.data(),1280,720,1280)) return 24;
    constexpr int rounds=200;
    volatile int guard=0;
    for (int i=0;i<20;++i)
        guard+=miraOCR::detail::may_have_linear_code(noisy_empty.data(),1280,720,1280);
    std::vector<double> timings;
    timings.reserve(rounds);
    for (int i=0;i<rounds;++i) {
        const auto started=std::chrono::steady_clock::now();
        guard+=miraOCR::detail::may_have_linear_code(noisy_empty.data(),1280,720,1280);
        timings.push_back(std::chrono::duration<double,std::micro>(
            std::chrono::steady_clock::now()-started).count());
    }
    std::sort(timings.begin(),timings.end());
    std::cout << "linear negative gate empty1280 p50_us=" << timings[99]
              << " p95_us=" << timings[189]
              << " guard=" << guard << '\n';
    const auto probe = [&](const std::vector<std::uint8_t>& pixels, int w, int h, int stride) {
        std::vector<double> durations;
        durations.reserve(rounds);
        for (int i=0;i<20;++i)
            guard+=miraOCR::detail::may_have_linear_code(pixels.data(),w,h,stride);
        for (int i=0;i<rounds;++i) {
            const auto start=std::chrono::steady_clock::now();
            guard+=miraOCR::detail::may_have_linear_code(pixels.data(),w,h,stride);
            durations.push_back(std::chrono::duration<double,std::micro>(
                std::chrono::steady_clock::now()-start).count());
        }
        std::sort(durations.begin(),durations.end());
        return std::pair<double,double>{durations[99],durations[189]};
    };
    const auto ean_top_gate=probe(ean_top,640,360,640);
    const auto code128_rot_gate=probe(rotated,sh,sw,sh);
    std::cout << "linear gate positives ean_top p50/p95_us=" << ean_top_gate.first
              << '/' << ean_top_gate.second << " code128_rot="
              << code128_rot_gate.first << '/' << code128_rot_gate.second << '\n';

    std::fill(source.begin(),source.end(),245);
    for (int sy=20;sy<100;++sy) for (int sx=40;sx<200;++sx)
        source[static_cast<size_t>(sy)*sw+sx]=20; // rettangolo nero, non barcode
    if (!miraOCR::detail::scan_linear(source.data(),sw,sh,sw,4).empty()) return 7;

    std::cout << "OK linear EAN-13/EAN-8/UPC-A/UPC-E/Code128 B+C/Code39, multipli, 0/90/180/270 gradi, checksum e basso contrasto\n";
}
