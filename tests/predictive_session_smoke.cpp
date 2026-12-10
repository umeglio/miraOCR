#include "miraOCR.hpp"

#include <algorithm>
#include <array>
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
constexpr std::array<std::string_view,10> Parity = {
    "LLLLLL","LLGLGG","LLGGLG","LLGGGL","LGLLGG",
    "LGGLLG","LGGGLL","LGLGLG","LGLGGL","LGGLGL"
};
constexpr std::array<std::string_view,21> QrRows = {
    "111111101100001111111","100000101101101000001","101110101111001011101",
    "101110100111001011101","101110101110101011101","100000100011101000001",
    "111111101010101111111","000000000001100000000","100111111110110010111",
    "010100001110111000001","001110100110001110111","001010011101011011000",
    "001111101100000100101","000000001111101011111","111111101100110001000",
    "100000101011101010110","101110101011100010111","101110101011110100000",
    "101110100110011010011","100000100000011010010","111111101101010101010"
};

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

std::string checked_ean13(std::string first_twelve) {
    require(first_twelve.size()==12,"seed EAN13 invalido");
    int sum=0;
    for (std::size_t i=0;i<first_twelve.size();++i)
        sum+=(first_twelve[i]-'0')*(i%2?3:1);
    first_twelve.push_back(static_cast<char>('0'+(10-sum%10)%10));
    return first_twelve;
}

std::string ean_bits(const std::string& value) {
    require(value.size()==13,"EAN13 invalido");
    std::string bits="101";
    const auto parity=Parity[static_cast<std::size_t>(value[0]-'0')];
    for (int i=1;i<7;++i) {
        const auto digit=static_cast<std::size_t>(value[static_cast<std::size_t>(i)]-'0');
        bits+=parity[static_cast<std::size_t>(i-1)]=='L' ? L[digit] : G[digit];
    }
    bits+="01010";
    for (int i=7;i<13;++i) bits+=R[static_cast<std::size_t>(value[static_cast<std::size_t>(i)]-'0')];
    bits+="101";
    require(bits.size()==95,"pattern EAN13 invalido");
    return bits;
}

struct Image {
    static constexpr int width=1080, height=500;
    std::vector<std::uint8_t> pixels = std::vector<std::uint8_t>(static_cast<std::size_t>(width)*height,255);

    void ean(int left,int top,const std::string& code) {
        const auto bits=ean_bits(code);
        constexpr int module=4;
        require(left>=0 && top>=0 && left+static_cast<int>(bits.size())*module<width && top+96<height,
                "EAN fuori frame");
        for (std::size_t i=0;i<bits.size();++i) if(bits[i]=='1')
            for (int y=top;y<top+96;++y) for (int dx=0;dx<module;++dx)
                pixels[static_cast<std::size_t>(y)*width+left+static_cast<int>(i)*module+dx]=0;
    }

    void qr(int left,int top) {
        constexpr int module=8;
        require(left>=0 && top>=0 && left+21*module<width && top+21*module<height,
                "QR fuori frame");
        for (int row=0;row<21;++row) {
            require(QrRows[static_cast<std::size_t>(row)].size()==21,"matrice QR fixture incompleta");
            for (int col=0;col<21;++col)
            if(QrRows[static_cast<std::size_t>(row)][static_cast<std::size_t>(col)]=='1')
                for(int dy=0;dy<module;++dy) for(int dx=0;dx<module;++dx)
                    pixels[static_cast<std::size_t>(top+row*module+dy)*width+
                           left+col*module+dx]=0;
        }
    }

    miraOCR::Frame frame() const {
        return {pixels.data(),width,height,width,miraOCR::PixelFormat::Gray8};
    }
};

bool has(const std::vector<miraOCR::Code>& codes,std::string_view format,std::string_view text) {
    return std::any_of(codes.begin(),codes.end(),[&](const auto& code) {
        return code.format==format && code.text==text;
    });
}

int count(const std::vector<miraOCR::Code>& codes,std::string_view format,std::string_view text) {
    return static_cast<int>(std::count_if(codes.begin(),codes.end(),[&](const auto& code) {
        return code.format==format && code.text==text;
    }));
}

} // namespace

int main() {
    try {
        const auto ean_a=checked_ean13("590123412345");
        const auto ean_b=checked_ean13("400638133393");
        Image initial;
        initial.ean(64,130,ean_a);
        initial.qr(828,128);
        miraOCR::ScanOptions options;
        options.max_codes=16;
        miraOCR::PredictiveArSession session(2,1500,4);

        const auto first=session.process(initial.frame(),1000,options);
        require(first.full_scan && first.detections.size()==2 &&
                has(first.detections,"ean_13",ean_a) &&
                has(first.detections,"qr_code","OCRCPP-QR-TEST"),
                "primo frame predittivo: full scan o codici errati");
        require(first.tracks.size()==2,"track iniziali errati");

        const auto second=session.process(initial.frame(),1033,options);
        require(!second.full_scan && second.detections.size()==2 &&
                has(second.detections,"ean_13",ean_a) &&
                has(second.detections,"qr_code","OCRCPP-QR-TEST"),
                "ROI non rilegge entrambi i codici sul frame corrente");
        require(std::all_of(second.tracks.begin(),second.tracks.end(),[](const auto& c) { return c.stable; }),
                "track non stabilizzati al secondo frame");

        Image moved;
        moved.ean(72,130,ean_a);
        moved.qr(828,128);
        const auto moved_result=session.process(moved.frame(),1066,options);
        require(!moved_result.full_scan && moved_result.detections.size()==2 &&
                has(moved_result.detections,"ean_13",ean_a) &&
                has(moved_result.detections,"qr_code","OCRCPP-QR-TEST"),
                "codice in moto dentro ROI non riletto");
        double before_x=-1, after_x=-1;
        for (const auto& c : second.detections)
            if (c.format=="ean_13" && c.text==ean_a) before_x=c.box.x;
        for (const auto& c : moved_result.detections)
            if (c.format=="ean_13" && c.text==ean_a) after_x=c.box.x;
        require(after_x > before_x+0.003,"box della detection non segue il frame mosso");

        Image arriving=moved;
        arriving.ean(64,350,ean_b);
        auto invalid_options = options;
        invalid_options.max_codes = 0;
        bool rejected = false;
        try { (void)session.process(arriving.frame(),1099,invalid_options); }
        catch (const std::invalid_argument&) { rejected = true; }
        require(rejected,"opzioni invalide accettate nella sessione predittiva");
        invalid_options = options;
        invalid_options.formats = {"formato_invalido"};
        rejected = false;
        try { (void)session.process(arriving.frame(),1099,invalid_options); }
        catch (const std::invalid_argument&) { rejected = true; }
        require(rejected,"formato invalido ha consumato il frame predittivo");
        const auto third=session.process(arriving.frame(),1099,options);
        require(third.full_scan && third.scene_changed && third.detections.size()==3 &&
                has(third.detections,"ean_13",ean_b),
                "nuovo EAN fuori ROI non recuperato nello stesso frame");

        Image vanished;
        vanished.ean(72,130,ean_a);
        vanished.ean(64,350,ean_b);
        const auto fourth=session.process(vanished.frame(),1132,options);
        require(!has(fourth.detections,"qr_code","OCRCPP-QR-TEST") &&
                has(fourth.tracks,"qr_code","OCRCPP-QR-TEST") &&
                fourth.detections.size()==2,
                "scomparsa QR: detection corrente confusa con track TTL");
        const auto expired=session.process(vanished.frame(),2633,options);
        require(!has(expired.detections,"qr_code","OCRCPP-QR-TEST") &&
                !has(expired.tracks,"qr_code","OCRCPP-QR-TEST"),
                "QR scomparso resta oltre TTL");

        miraOCR::PredictiveArSession filtered(2,1500,4);
        auto only_ean = options;
        only_ean.formats = {"ean_13"};
        const auto first_filter = filtered.process(initial.frame(),3000,only_ean);
        require(first_filter.full_scan && first_filter.detections.size()==1 &&
                has(first_filter.detections,"ean_13",ean_a),
                "filtro iniziale EAN non rispettato");
        const auto expanded = filtered.process(initial.frame(),3033,options);
        require(expanded.full_scan && expanded.detections.size()==2 &&
                has(expanded.detections,"qr_code","OCRCPP-QR-TEST"),
                "allargamento formati non provoca scansione piena");
        auto only_qr = options;
        only_qr.formats = {"qr_code"};
        const auto narrowed = filtered.process(initial.frame(),3066,only_qr);
        require(narrowed.full_scan && narrowed.detections.size()==1 &&
                has(narrowed.detections,"qr_code","OCRCPP-QR-TEST") &&
                !has(narrowed.tracks,"ean_13",ean_a),
                "restringimento formati conserva track non ammesso");
        auto smaller_limit = only_qr;
        smaller_limit.max_codes = 1;
        require(filtered.process(initial.frame(),3099,smaller_limit).full_scan,
                "cambio max_codes non provoca scansione piena");
        auto photo_option = smaller_limit;
        photo_option.thorough_photo = true;
        require(filtered.process(initial.frame(),3132,photo_option).full_scan,
                "cambio thorough_photo non provoca scansione piena");

        miraOCR::PredictiveArSession large_limit(2,1500,8);
        auto above_track_cap = options;
        above_track_cap.max_codes = 49;
        require(large_limit.process(initial.frame(),3200,above_track_cap).full_scan &&
                large_limit.process(initial.frame(),3233,above_track_cap).full_scan,
                "max_codes>48 deve mantenere scansione piena");

        miraOCR::PredictiveArSession periodic(2,1500,4);
        require(periodic.process(initial.frame(),4000,options).full_scan,"periodic frame iniziale non full");
        int roi_frames=0;
        bool refreshed=false;
        for(int i=1;i<=5;++i) {
            const auto result=periodic.process(initial.frame(),4000+i*33,options);
            if(result.full_scan) { refreshed=true; break; }
            ++roi_frames;
        }
        require(refreshed && roi_frames<=3,"refresh pieno oltre bound 4 frame");

        // Due codici identici in posizioni diverse devono restare distinti.
        Image twins;
        twins.ean(64,130,ean_a);
        twins.ean(64,350,ean_a);
        miraOCR::PredictiveArSession twin_session(2,1500,4);
        const auto twin_first=twin_session.process(twins.frame(),5000,options);
        const auto twin_second=twin_session.process(twins.frame(),5033,options);
        require(count(twin_first.detections,"ean_13",ean_a)==2 &&
                count(twin_second.detections,"ean_13",ean_a)==2,
                "codici identici in due box fusi");

        std::cout << "OK session predittiva: frame full/ROI, 3 codici, ingresso, scomparsa, TTL,"
                     " refresh <=4, duplicati separati\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL session predittiva: " << e.what() << '\n';
        return 1;
    }
}
