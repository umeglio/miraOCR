#include "miraOCR.hpp"
#include "internal/frame_prediction.hpp"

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

constexpr int kWidth = 640, kHeight = 360;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

std::vector<std::uint8_t> background(int width = kWidth, int height = kHeight, int phase = 0) {
    std::vector<std::uint8_t> image(static_cast<std::size_t>(width) * height);
    for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
        const int noise = ((x*13 + y*17 + phase) % 5) - 2;
        image[static_cast<std::size_t>(y)*width+x] =
            static_cast<std::uint8_t>(220 + x/120 - y/150 + noise);
    }
    return image;
}

void symbol(std::vector<std::uint8_t>& image, int width, int height,
            int x0, int y0, int w, int h, std::uint8_t dark = 30) {
    require(x0 >= 0 && y0 >= 0 && x0+w <= width && y0+h <= height, "fixture fuori frame");
    for (int y = y0; y < y0+h; ++y) for (int x = x0; x < x0+w; ++x)
        if (((x-x0)/4 + (y-y0)/4) % 2 == 0)
            image[static_cast<std::size_t>(y)*width+x] = dark;
}

miraOCR::Code code(const char* format, const char* text, int x, int y, int w, int h,
                  int width = kWidth, int height = kHeight) {
    miraOCR::Code value;
    value.format = format;
    value.text = text;
    value.box = {static_cast<double>(x)/width, static_cast<double>(y)/height,
                 static_cast<double>(w)/width, static_cast<double>(h)/height};
    value.stable = true;
    value.hits = 2;
    return value;
}

miraOCR::Frame frame(const std::vector<std::uint8_t>& image, int width = kWidth,
                    int height = kHeight) {
    return {image.data(),width,height,width,miraOCR::PixelFormat::Gray8};
}

bool contains(const std::vector<miraOCR::detail::PredictedRegion>& regions,
              int x, int y) {
    return std::any_of(regions.begin(),regions.end(),[&](const auto& region) {
        return x >= region.x && y >= region.y &&
               x < region.x + region.width && y < region.y + region.height;
    });
}

std::vector<std::uint8_t> low_contrast_ean8(int& width, int& height) {
    constexpr std::array<std::string_view,10> left = {
        "0001101","0011001","0010011","0111101","0100011",
        "0110001","0101111","0111011","0110111","0001011"
    };
    constexpr std::array<std::string_view,10> right = {
        "1110010","1100110","1101100","1000010","1011100",
        "1001110","1010000","1000100","1001000","1110100"
    };
    constexpr std::string_view digits = "48512343";
    std::string bits = "101";
    for (int i = 0; i < 4; ++i) bits += left[static_cast<std::size_t>(digits[i]-'0')];
    bits += "01010";
    for (int i = 4; i < 8; ++i) bits += right[static_cast<std::size_t>(digits[i]-'0')];
    bits += "101";
    width = 300; height = 100;
    std::vector<std::uint8_t> image(static_cast<std::size_t>(width)*height,220);
    for (std::size_t bit = 0; bit < bits.size(); ++bit) if (bits[bit]=='1')
        for (int y = 16; y < 84; ++y) for (int dx = 0; dx < 3; ++dx)
            image[static_cast<std::size_t>(y)*width+25+static_cast<int>(bit)*3+dx]=198;
    return image;
}

std::vector<std::uint8_t> low_contrast_qr(int& width, int& height) {
    constexpr std::array<std::string_view,21> rows = {
        "111111101100001111111","100000101101101000001","101110101111001011101",
        "101110100111001011101","101110101110101011101","100000100011101000001",
        "111111101010101111111","000000000001100000000","100111111110110010111",
        "010100001110111000001","001110100110001110111","001010011101011011000",
        "001111101100000100101","000000001111101011111","111111101100110001000",
        "100000101011101010110","101110101011100010111","101110101011110100000",
        "101110100110011010011","100000100000011010010","111111101101010101010"
    };
    width = 210; height = 210;
    std::vector<std::uint8_t> image(static_cast<std::size_t>(width)*height,200);
    for (int row = 0; row < 21; ++row) for (int col = 0; col < 21; ++col)
        if (rows[static_cast<std::size_t>(row)][static_cast<std::size_t>(col)] == '1')
            for (int dy = 0; dy < 6; ++dy) for (int dx = 0; dx < 6; ++dx)
                image[static_cast<std::size_t>(36+row*6+dy)*width+36+col*6+dx] = 176;
    return image;
}

} // namespace

int main() {
    try {
        using miraOCR::detail::FramePredictor;
        auto image = background();
        symbol(image,kWidth,kHeight,60,60,96,80);
        symbol(image,kWidth,kHeight,420,210,80,80);
        const auto first_code = code("ean_13","5901234123457",60,60,96,80);
        const auto second_code = code("qr_code","ALTRA-ZONA",420,210,80,80);
        FramePredictor predictor(4);

        const auto first = predictor.plan(frame(image),{},1000);
        require(first.full_scan && first.regions.empty(),"primo frame non full-scan");
        const auto tracked = std::vector<miraOCR::Code>{first_code,second_code};
        const auto second = predictor.plan(frame(image),tracked,1033);
        require(!second.full_scan && second.regions.size()==2,
                "codici noti non proposti come due ROI");
        require(contains(second.regions,108,100) && contains(second.regions,460,250),
                "centri dei due codici non coperti");

        auto moved_image = background(kWidth,kHeight,1);
        symbol(moved_image,kWidth,kHeight,70,60,96,80);
        symbol(moved_image,kWidth,kHeight,420,210,80,80);
        const auto moved = predictor.plan(frame(moved_image),tracked,1066);
        require(!moved.full_scan && contains(moved.regions,118,100),
                "piccolo movimento dentro ROI forza full scan o perde centro");
        const auto moved_code = code("ean_13","5901234123457",70,60,96,80);

        auto incoming = moved_image;
        symbol(incoming,kWidth,kHeight,275,20,68,68);
        const auto new_code_plan = predictor.plan(frame(incoming),{moved_code,second_code},1099);
        require(new_code_plan.full_scan && new_code_plan.scene_changed &&
                new_code_plan.changed_tiles >= 2,
                "nuovo codice fuori ROI non provoca recupero full-frame");

        // Nessun risultato viene memorizzato dal predittore: senza track il
        // piano successivo deve ricominciare con una scansione completa.
        const auto vanished = predictor.plan(frame(background()),{},1132);
        require(vanished.full_scan && vanished.regions.empty(),
                "assenza di codici confermati non provoca full scan");

        predictor.reset();
        predictor.plan(frame(image),{},2000);
        int roi_frames = 0;
        bool periodic_full = false;
        for (int i = 1; i <= 5; ++i) {
            const auto plan = predictor.plan(frame(image),tracked,2000+i*33);
            if (plan.full_scan) { periodic_full = true; break; }
            ++roi_frames;
        }
        require(periodic_full && roi_frames <= 3,
                "refresh periodico non limita il ritardo dei nuovi codici");

        predictor.reset();
        predictor.plan(frame(image),{},3000);
        const auto resized = background(320,180);
        const auto size_plan = predictor.plan(frame(resized,320,180),{},3033);
        require(size_plan.full_scan,"cambio dimensioni non forza scansione completa");

        FramePredictor many_tracks(8);
        const auto wide_blank = background(1280,720);
        require(many_tracks.plan(frame(wide_blank,1280,720),{},4000).full_scan,
                "inizio molte ROI non full");
        std::vector<miraOCR::Code> thirty_three;
        for (int i=0;i<33;++i) {
            miraOCR::Code item;
            item.format="ean_13";
            item.text="TRACK-"+std::to_string(i);
            item.box={static_cast<double>(20+(i%11)*105)/1280,
                      static_cast<double>(20+(i/11)*180)/720,
                      16.0/1280,16.0/720};
            thirty_three.push_back(std::move(item));
        }
        const auto planned33=many_tracks.plan(frame(wide_blank,1280,720),thirty_three,4033);
        require(!planned33.full_scan && planned33.regions.size()==33,
                "il predittore ha troncato 33 track validi");

        // Early-out Gray8: rumore +/-2 e gradiente lento non sono bordi.
        const auto blank = background(1280,720);
        require(!miraOCR::detail::has_strong_edges_gray8(blank.data(),1280,720,1280),
                "rumore di sensore scambiato per bordo alto contrasto");
        const auto blank_summary = miraOCR::detail::summarize_gray8_edges(blank.data(),1280,720,1280);
        const auto blank_extrema = std::minmax_element(blank.begin(),blank.end());
        require(blank_summary.valid && !blank_summary.has_strong_edge &&
                blank_summary.minimum == *blank_extrema.first &&
                blank_summary.maximum == *blank_extrema.second && blank_summary.span() < 30,
                "summary Gray8 vuoto non esatto o filtro rumore errato");
        const auto blank_gate = miraOCR::detail::summarize_until_strong_gray8(blank.data(),1280,720,1280);
        require(blank_gate.valid && blank_gate.complete && !blank_gate.has_strong_edge &&
                blank_gate.minimum == *blank_extrema.first &&
                blank_gate.maximum == *blank_extrema.second && blank_gate.span() < 48,
                "gate QR su vuoto rumoroso non esatto");
        auto last_pixel = blank;
        last_pixel.back() = 0;
        require(miraOCR::detail::has_strong_edges_gray8(last_pixel.data(),1280,720,1280),
                "bordo nell'ultimo pixel non rilevato");
        const auto last_summary = miraOCR::detail::summarize_gray8_edges(last_pixel.data(),1280,720,1280);
        require(last_summary.has_strong_edge && last_summary.minimum == 0 &&
                last_summary.maximum == *blank_extrema.second,
                "summary non legge l'ultimo pixel");
        const auto last_gate = miraOCR::detail::summarize_until_strong_gray8(last_pixel.data(),1280,720,1280);
        require(last_gate.valid && last_gate.has_strong_edge && !last_gate.complete,
                "gate QR non trova bordo finale");
        std::vector<std::uint8_t> one_column(20,220);
        one_column[10] = 0;
        require(miraOCR::detail::has_strong_edges_gray8(one_column.data(),1,20,1),
                "bordo verticale della prima colonna non rilevato");
        std::vector<std::uint8_t> soft_ramp(32u*12u,220);
        for (int step = 0; step < 6; ++step)
            for (int y = 0; y < 12; ++y)
                soft_ramp[static_cast<std::size_t>(y)*32+10+step] =
                    static_cast<std::uint8_t>(220-step*3);
        for (int y = 0; y < 12; ++y)
            for (int x = 16; x < 32; ++x)
                soft_ramp[static_cast<std::size_t>(y)*32+x] = 205;
        require(miraOCR::detail::has_strong_edges_gray8(soft_ramp.data(),32,12,32),
                "transizione sfumata su quattro pixel persa");
        std::vector<std::uint8_t> padded(32u*16u,220);
        for (int y = 0; y < 16; ++y)
            std::fill(padded.begin()+static_cast<std::ptrdiff_t>(y*32+16),
                      padded.begin()+static_cast<std::ptrdiff_t>(y*32+32),0);
        require(!miraOCR::detail::has_strong_edges_gray8(padded.data(),16,16,32),
                "padding dello stride letto come immagine");
        const auto padded_summary = miraOCR::detail::summarize_gray8_edges(padded.data(),16,16,32);
        require(padded_summary.valid && padded_summary.minimum == 220 &&
                padded_summary.maximum == 220 && !padded_summary.has_strong_edge,
                "summary legge il padding dello stride");
        const auto padded_gate = miraOCR::detail::summarize_until_strong_gray8(padded.data(),16,16,32);
        require(padded_gate.valid && padded_gate.complete && padded_gate.minimum == 220 &&
                padded_gate.maximum == 220 && !padded_gate.has_strong_edge,
                "gate QR legge il padding dello stride");
        auto ean_low_contrast = background(320,120);
        symbol(ean_low_contrast,320,120,40,20,170,70,205);
        require(miraOCR::detail::has_strong_edges_gray8(ean_low_contrast.data(),320,120,320),
                "EAN a contrasto moderato eliminato dal prepass");
        auto qr_low_contrast = background(320,120);
        symbol(qr_low_contrast,320,120,180,20,70,70,207);
        require(miraOCR::detail::has_strong_edges_gray8(qr_low_contrast.data(),320,120,320),
                "QR a contrasto moderato eliminato dal prepass");
        int real_width = 0, real_height = 0;
        const auto ean_fixture = low_contrast_ean8(real_width,real_height);
        const auto ean_summary = miraOCR::detail::summarize_gray8_edges(
            ean_fixture.data(),real_width,real_height,real_width);
        require(ean_summary.has_strong_edge && ean_summary.minimum == 198 &&
                ean_summary.maximum == 220,
                "EAN-8 vero a contrasto 22 perso dal summary");
        const auto ean_gate = miraOCR::detail::summarize_until_strong_gray8(
            ean_fixture.data(),real_width,real_height,real_width);
        require(ean_gate.has_strong_edge && !ean_gate.complete,
                "EAN-8 vero a contrasto 22 perso dal gate QR");
        const auto qr_fixture = low_contrast_qr(real_width,real_height);
        const auto qr_summary = miraOCR::detail::summarize_gray8_edges(
            qr_fixture.data(),real_width,real_height,real_width);
        require(qr_summary.has_strong_edge && qr_summary.minimum == 176 &&
                qr_summary.maximum == 200,
                "QR vero a contrasto 24 perso dal summary");
        const auto qr_gate = miraOCR::detail::summarize_until_strong_gray8(
            qr_fixture.data(),real_width,real_height,real_width);
        require(qr_gate.has_strong_edge && !qr_gate.complete,
                "QR vero a contrasto 24 perso dal gate QR");

        volatile std::uint64_t guard = 0;
        constexpr int rounds = 400;
        const auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < rounds; ++i)
            guard += miraOCR::detail::has_strong_edges_gray8(blank.data(),1280,720,1280);
        const auto elapsed = std::chrono::duration<double,std::micro>(
            std::chrono::steady_clock::now()-start).count()/rounds;
        const auto summary_start = std::chrono::steady_clock::now();
        for (int i = 0; i < rounds; ++i) {
            const auto result = miraOCR::detail::summarize_gray8_edges(blank.data(),1280,720,1280);
            guard += result.minimum + result.maximum + result.has_strong_edge;
        }
        const auto summary_elapsed = std::chrono::duration<double,std::micro>(
            std::chrono::steady_clock::now()-summary_start).count()/rounds;
        const auto gate_start = std::chrono::steady_clock::now();
        for (int i = 0; i < rounds; ++i) {
            const auto result = miraOCR::detail::summarize_until_strong_gray8(blank.data(),1280,720,1280);
            guard += result.minimum + result.maximum + result.has_strong_edge + result.complete;
        }
        const auto gate_elapsed = std::chrono::duration<double,std::micro>(
            std::chrono::steady_clock::now()-gate_start).count()/rounds;
        auto large = background(1280,720);
        symbol(large,1280,720,160,120,128,128);
        symbol(large,1280,720,900,480,100,100);
        const auto large_tracks = std::vector<miraOCR::Code>{
            code("qr_code","PRIMO",160,120,128,128,1280,720),
            code("ean_13","SECONDO",900,480,100,100,1280,720)
        };
        FramePredictor large_predictor(8);
        large_predictor.plan(frame(large,1280,720),{},4000);
        const auto predict_start = std::chrono::steady_clock::now();
        for (int i = 0; i < rounds; ++i) {
            const auto plan = large_predictor.plan(frame(large,1280,720),large_tracks,4033+i*33);
            guard += plan.regions.size() + plan.changed_tiles + plan.full_scan;
        }
        const auto predict_elapsed = std::chrono::duration<double,std::micro>(
            std::chrono::steady_clock::now()-predict_start).count()/rounds;
        std::cout << "OK predictor: due ROI, moto, nuovo, scomparsa, refresh <=4 frame; "
                  << "empty1280 edge prepass mean_us=" << elapsed
                  << " exact_summary mean_us=" << summary_elapsed
                  << " qr_gate mean_us=" << gate_elapsed
                  << " predict1280 mean_us=" << predict_elapsed << " guard=" << guard << '\n';
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL frame predictor: " << e.what() << '\n';
        return 1;
    }
}
