#include "internal/linear_native.hpp"
#include "internal/linear_photo.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr std::array<std::string_view,10> L = {
    "0001101","0011001","0010011","0111101","0100011",
    "0110001","0101111","0111011","0110111","0001011"};
constexpr std::array<std::string_view,10> G = {
    "0100111","0110011","0011011","0100001","0011101",
    "0111001","0000101","0010001","0001001","0010111"};
constexpr std::array<std::string_view,10> R = {
    "1110010","1100110","1101100","1000010","1011100",
    "1001110","1010000","1000100","1001000","1110100"};

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

std::string bits_ean13(std::string_view value) {
    check(value.size()==13,"EAN-13 fixture length");
    check(miraOCR::detail::linear_detail::check_ean13(std::string(value))==value[12]-'0',
          "EAN-13 fixture checksum");
    const auto* parity=miraOCR::detail::linear_detail::kEan13Parity[value[0]-'0'];
    std::string bits="101";
    for (int i=0;i<6;++i) {
        const int digit=value[static_cast<std::size_t>(i+1)]-'0';
        bits+=parity[i]=='G'?G[static_cast<std::size_t>(digit)]:L[static_cast<std::size_t>(digit)];
    }
    bits+="01010";
    for (int i=7;i<13;++i)
        bits+=R[static_cast<std::size_t>(value[static_cast<std::size_t>(i)]-'0')];
    bits+="101";
    check(bits.size()==95,"EAN-13 fixture modules");
    return bits;
}

void draw(std::vector<std::uint8_t>& image, int width, int height, int stride,
          int x, int y, int module, int bar_height, std::string_view bits) {
    check(x>=0 && y>=0 && module>0 && bar_height>0 &&
          x+static_cast<int>(bits.size())*module<=width && y+bar_height<=height,
          "EAN-13 fixture bounds");
    for (int dy=0;dy<bar_height;++dy)
        for (std::size_t i=0;i<bits.size();++i) if(bits[i]=='1')
            for (int dx=0;dx<module;++dx)
                image[static_cast<std::size_t>(y+dy)*stride+x+
                      static_cast<int>(i)*module+dx]=0;
}

bool contains(const std::vector<miraOCR::detail::LinearHit>& hits,
              std::string_view format, std::string_view text) {
    return std::any_of(hits.begin(),hits.end(),[&](const auto& hit) {
        return hit.format==format && hit.text==text;
    });
}

void test_synthetic() {
    constexpr int width=400,height=220,stride=413;
    std::vector<std::uint8_t> frame(static_cast<std::size_t>(stride)*height,255);
    const auto isbn=bits_ean13("9780804816632");
    draw(frame,width,height,stride,40,60,2,100,isbn);
    const auto hits=miraOCR::detail::scan_linear_photo_extra(
        frame.data(),width,height,stride,16,{});
    check(hits.size()==1 && contains(hits,"ean_13","9780804816632"),
          "photo EAN-13 synthetic");
    check(hits[0].x>=39 && hits[0].x<=42 && hits[0].w>=188 && hits[0].h>0,
          "photo pixel coordinates");
    check(miraOCR::detail::scan_linear_photo_extra(
        frame.data(),width,height,stride,16,hits).empty(),"existing hit dedup");
    check(miraOCR::detail::scan_linear_photo_extra(
        frame.data(),width,height,stride,1,hits).empty(),"total result budget");
    check(miraOCR::detail::scan_linear_photo_extra(
        nullptr,width,height,stride,16,{}).empty(),"null frame");
    check(miraOCR::detail::scan_linear_photo_extra(
        frame.data(),width,height,width-1,16,{}).empty(),"invalid stride");

    const auto upc=bits_ean13("0031415926531");
    std::fill(frame.begin(),frame.end(),255);
    draw(frame,width,height,stride,40,60,2,100,upc);
    const auto upc_hits=miraOCR::detail::scan_linear_photo_extra(
        frame.data(),width,height,stride,16,{});
    check(upc_hits.size()==1 && contains(upc_hits,"upc_a","031415926531"),
          "photo UPC-A synthetic");

    constexpr int tall=300;
    std::vector<std::uint8_t> repeated(static_cast<std::size_t>(stride)*tall,255);
    draw(repeated,width,tall,stride,40,20,2,70,isbn);
    draw(repeated,width,tall,stride,40,170,2,70,isbn);
    const auto two=miraOCR::detail::scan_linear_photo_extra(
        repeated.data(),width,tall,stride,16,{});
    check(two.size()==2,"distinct identical EANs must survive dedup");
    std::fill(repeated.begin(),repeated.end(),255);
    draw(repeated,width,tall,stride,40,20,2,70,isbn);
    draw(repeated,width,tall,stride,40,98,2,70,isbn); // solo 8 pixel di separazione
    const auto close=miraOCR::detail::scan_linear_photo_extra(
        repeated.data(),width,tall,stride,16,{});
    check(close.size()==2,"nearby identical EANs must remain separate");

    constexpr int four_height=400;
    std::vector<std::uint8_t> four(static_cast<std::size_t>(stride)*four_height,255);
    for (int y : {20,100,180,260}) draw(four,width,four_height,stride,40,y,2,60,isbn);
    const auto four_hits=miraOCR::detail::scan_linear_photo_extra(
        four.data(),width,four_height,stride,16,{});
    check(four_hits.size()==4,"four separate EAN bands must all be decoded");
    const auto three_budget=miraOCR::detail::scan_linear_photo_extra(
        four.data(),width,four_height,stride,3,{});
    check(three_budget.size()==3,"photo result budget across bands");
}

void test_external_photo() {
    const char* path=std::getenv("MIRAOCR_EAN632_GRAY8");
    if (!path || !*path) {
        std::cout << "SKIP external EAN632 (set MIRAOCR_EAN632_GRAY8)\n";
        return;
    }
    constexpr int width=480,height=360;
    std::ifstream input(path,std::ios::binary);
    check(static_cast<bool>(input),"cannot open external EAN632 Gray8");
    const std::vector<std::uint8_t> gray(std::istreambuf_iterator<char>{input},{});
    check(gray.size()==static_cast<std::size_t>(width)*height,
          "external EAN632 Gray8 size");
    const auto existing=miraOCR::detail::scan_linear(gray.data(),width,height,width,16);
    check(!contains(existing,"ean_13","9780804816632"),
          "external fixture no longer exercises photo fallback");
    const auto extra=miraOCR::detail::scan_linear_photo_extra(
        gray.data(),width,height,width,16,existing);
    check(extra.size()==1 && contains(extra,"ean_13","9780804816632"),
          "external EAN632 photo fallback");
    std::cout << "OK external EAN632\n";

    constexpr int canvas_height=1440, paste_y=1080;
    std::vector<std::uint8_t> canvas(static_cast<std::size_t>(width)*canvas_height,255);
    for (int y=0;y<height;++y)
        std::copy_n(gray.data()+static_cast<std::size_t>(y)*width,width,
                    canvas.data()+static_cast<std::size_t>(paste_y+y)*width);
    const auto tall_existing=miraOCR::detail::scan_linear(
        canvas.data(),width,canvas_height,width,16);
    check(!contains(tall_existing,"ean_13","9780804816632"),
          "tall external fixture no longer exercises photo fallback");
    const auto tall_extra=miraOCR::detail::scan_linear_photo_extra(
        canvas.data(),width,canvas_height,width,16,tall_existing);
    check(tall_extra.size()==1 && contains(tall_extra,"ean_13","9780804816632"),
          "tall offcenter EAN632 photo fallback");
    check(tall_extra[0].y>=paste_y && tall_extra[0].y+tall_extra[0].h<=canvas_height,
          "tall offcenter pixel coordinates");
    std::cout << "OK external EAN632 at y=" << paste_y << " in tall frame\n";
}

} // namespace

int main() {
    try {
        test_synthetic();
        test_external_photo();
        std::cout << "OK photo EAN/UPC, coordinates, dedup and result budget\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
