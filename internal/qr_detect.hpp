#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>
#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#endif
#if defined(_MSC_VER)
#include <intrin.h>
#endif
#include "qr_negative_bound.hpp"

namespace miraOCR::detail {

struct QrCandidate {
    std::vector<std::uint8_t> modules; // 0=bianco, 1=nero; row-major
    int side = 0;
    double x = 0, y = 0, w = 0, h = 0; // pixel del frame originale
};

namespace qr_linear_negative_impl {

inline bool valid_input(const std::uint8_t* gray,int width,int height,int stride,
                        int threshold) {
    return gray && width>=21 && height>=21 && width<=8192 && height<=8192 &&
           static_cast<std::uint64_t>(width)*height<=64u*1024u*1024u &&
           stride>=width && threshold>=0 && threshold<=255;
}

inline unsigned popcount16(unsigned bits) {
    bits -= (bits >> 1) & 0x55555555u;
    bits = (bits & 0x33333333u) + ((bits >> 2) & 0x33333333u);
    return (((bits + (bits >> 4)) & 0x0f0f0f0fu) * 0x01010101u) >> 24;
}

inline bool no_four_vertical_transitions(const std::uint8_t* gray,int width,int height,
                                         int stride,int threshold) {
    if(!valid_input(gray,width,height,stride,threshold))return false;
    std::vector<std::uint8_t> counts(static_cast<std::size_t>(width),0);
    for(int y=1;y<height;++y) {
        const auto* row=gray+static_cast<std::size_t>(y)*stride;
        const auto* above=row-stride;
        int x=0;
#if (defined(__SSE2__) || defined(_M_X64)) && !defined(MIRAOCR_QR_LINEAR_SCALAR)
        const __m128i sign=_mm_set1_epi8(static_cast<char>(0x80));
        const __m128i t=_mm_set1_epi8(static_cast<char>(threshold^0x80));
        const __m128i one=_mm_set1_epi8(1),three=_mm_set1_epi8(3);
        for(;x+16<=width;x+=16) {
            const auto curr=_mm_loadu_si128(reinterpret_cast<const __m128i*>(row+x));
            const auto prev=_mm_loadu_si128(reinterpret_cast<const __m128i*>(above+x));
            const auto a=_mm_cmplt_epi8(_mm_xor_si128(curr,sign),t);
            const auto b=_mm_cmplt_epi8(_mm_xor_si128(prev,sign),t);
            const auto changes=_mm_and_si128(_mm_xor_si128(a,b),one);
            const auto old=_mm_loadu_si128(reinterpret_cast<const __m128i*>(counts.data()+x));
            const auto next=_mm_add_epi8(old,changes);
            if(_mm_movemask_epi8(_mm_cmpgt_epi8(next,three)))return false;
            _mm_storeu_si128(reinterpret_cast<__m128i*>(counts.data()+x),next);
        }
#endif
        for(;x<width;++x) {
            counts[static_cast<std::size_t>(x)] +=
                (row[x]<threshold)!=(above[x]<threshold);
            if(counts[static_cast<std::size_t>(x)]>=4)return false;
        }
    }
    return true;
}

inline bool two_dimensional_edges_direct(const std::uint8_t* gray,int width,int height,
                                         int stride,int threshold) {
    if(!valid_input(gray,width,height,stride,threshold))return true;
    std::uint64_t binary_horizontal=0,binary_vertical=0;
    std::uint64_t raw_horizontal=0,raw_vertical=0;
    unsigned binary_vertical_rows=0,raw_vertical_rows=0;
    for(int y=2;y<height;y+=2) {
        const auto* row=gray+static_cast<std::size_t>(y)*stride;
        const auto* above=row-2*stride;
        unsigned bvr=0,rvr=0;
        int x=2;
#if (defined(__SSE2__) || defined(_M_X64)) && !defined(MIRAOCR_QR_LINEAR_SCALAR)
        const __m128i sign=_mm_set1_epi8(static_cast<char>(0x80));
        const __m128i t=_mm_set1_epi8(static_cast<char>(threshold^0x80));
        const __m128i limit=_mm_set1_epi8(static_cast<char>(7^0x80));
        const auto absdiff=[](__m128i a,__m128i b) {
            return _mm_max_epu8(_mm_subs_epu8(a,b),_mm_subs_epu8(b,a));
        };
        for(;x+16<=width;x+=16) {
            const auto curr=_mm_loadu_si128(reinterpret_cast<const __m128i*>(row+x));
            const auto left=_mm_loadu_si128(reinterpret_cast<const __m128i*>(row+x-2));
            const auto up=_mm_loadu_si128(reinterpret_cast<const __m128i*>(above+x));
            const auto sh=_mm_cmpgt_epi8(_mm_xor_si128(absdiff(curr,left),sign),limit);
            const auto sv=_mm_cmpgt_epi8(_mm_xor_si128(absdiff(curr,up),sign),limit);
            const auto current_black=_mm_cmplt_epi8(_mm_xor_si128(curr,sign),t);
            const auto left_black=_mm_cmplt_epi8(_mm_xor_si128(left,sign),t);
            const auto up_black=_mm_cmplt_epi8(_mm_xor_si128(up,sign),t);
            constexpr unsigned even=0x5555u;
            const unsigned rh=static_cast<unsigned>(_mm_movemask_epi8(sh))&even;
            const unsigned rv=static_cast<unsigned>(_mm_movemask_epi8(sv))&even;
            const unsigned bh=static_cast<unsigned>(_mm_movemask_epi8(
                _mm_and_si128(sh,_mm_xor_si128(current_black,left_black))))&even;
            const unsigned bv=static_cast<unsigned>(_mm_movemask_epi8(
                _mm_and_si128(sv,_mm_xor_si128(current_black,up_black))))&even;
            raw_horizontal+=popcount16(rh);
            raw_vertical+=popcount16(rv);
            binary_horizontal+=popcount16(bh);
            binary_vertical+=popcount16(bv);
            rvr+=popcount16(rv);
            bvr+=popcount16(bv);
        }
#endif
        for(;x<width;x+=2) {
            const bool sh=std::abs(static_cast<int>(row[x])-row[x-2])>=8;
            const bool sv=std::abs(static_cast<int>(row[x])-above[x])>=8;
            const bool bh=sh && ((row[x]<threshold)^(row[x-2]<threshold));
            const bool bv=sv && ((row[x]<threshold)^(above[x]<threshold));
            raw_horizontal+=sh;raw_vertical+=sv;
            binary_horizontal+=bh;binary_vertical+=bv;
            rvr+=sv;bvr+=bv;
        }
        raw_vertical_rows+=rvr>=4;
        binary_vertical_rows+=bvr>=4;
    }
    const auto balanced=[](std::uint64_t h,std::uint64_t v) {
        return h>=20 && v>=20 && std::min(h,v)*6>=std::max(h,v);
    };
    return (binary_vertical_rows>=6 && balanced(binary_horizontal,binary_vertical)) ||
           (raw_vertical_rows>=6 && balanced(raw_horizontal,raw_vertical));
}

inline bool negative_before_full(const std::uint8_t* gray,int width,int height,
                                 int stride,int threshold) {
    // Il proiettivo usa una terza soglia nel perimetro piccolo.
    if(!valid_input(gray,width,height,stride,threshold) ||
       (width<=256 && height<=256))return false;
    // find_qr_candidates() termina prima dell'adattiva quando i candidati
    // globali sono vuoti e has_two_dimensional_edges() e' falso. Quattro
    // transizioni verticali sono necessarie a ogni cross-check di un finder.
    return no_four_vertical_transitions(gray,width,height,stride,threshold) &&
           !two_dimensional_edges_direct(gray,width,height,stride,threshold);
}

} // namespace qr_linear_negative_impl

namespace qr_coverage_impl {

inline unsigned popcount16(unsigned bits) {
    bits -= (bits >> 1) & 0x55555555u;
    bits = (bits & 0x33333333u) + ((bits >> 2) & 0x33333333u);
    return (((bits + (bits >> 4)) & 0x0f0f0f0fu) * 0x01010101u) >> 24;
}

inline int first_bit(unsigned bits) {
#if defined(_MSC_VER)
    unsigned long index=0;
    _BitScanForward(&index,bits);
    return static_cast<int>(index);
#else
    return __builtin_ctz(bits);
#endif
}

template <bool Multi>
inline bool scan_segment(const std::uint8_t* row, const std::uint8_t* prior,
                         const std::uint8_t* prior2, int y, int first, int last,
                         unsigned& h7, unsigned& h8,
                         std::vector<std::uint16_t>& v7,
                         std::vector<std::uint16_t>& v8) {
    const auto scalar = [&](int x) {
        const int dx1=x>0?std::abs(static_cast<int>(row[x])-row[x-1]):0;
        const int dx2=x>1?std::abs(static_cast<int>(row[x])-row[x-2]):0;
        const int dy1=y>0?std::abs(static_cast<int>(row[x])-prior[x]):0;
        const int dy2=y>1?std::abs(static_cast<int>(row[x])-prior2[x]):0;
        h7 += dx1>=7 || dx2>=8;
        if constexpr (!Multi) h8 += dx1>=8 || dx2>=8;
        v7[static_cast<std::size_t>(x)] += dy1>=7 || dy2>=8;
        if constexpr (!Multi) v8[static_cast<std::size_t>(x)] += dy1>=8 || dy2>=8;
        if constexpr (Multi) return h7<8 && v7[static_cast<std::size_t>(x)]<8;
        else return h8<8 && v8[static_cast<std::size_t>(x)]<8;
    };
    int x=first;
    for(;x<last && x<2;++x) if(!scalar(x))return false;
#if (defined(__SSE2__) || defined(_M_X64)) && !defined(MIRAOCR_QR_COVER_SCALAR)
    const __m128i sign=_mm_set1_epi8(static_cast<char>(0x80));
    const __m128i limit6=_mm_set1_epi8(static_cast<char>(6 ^ 0x80));
    const __m128i limit7=_mm_set1_epi8(static_cast<char>(7 ^ 0x80));
    const auto absdiff=[](__m128i a,__m128i b) {
        return _mm_max_epu8(_mm_subs_epu8(a,b),_mm_subs_epu8(b,a));
    };
    const auto greater=[&](__m128i a,__m128i limit) {
        return _mm_cmpgt_epi8(_mm_xor_si128(a,sign),limit);
    };
    for(;x+16<=last;x+=16) {
        const auto curr=_mm_loadu_si128(reinterpret_cast<const __m128i*>(row+x));
        const auto dx1=absdiff(curr,_mm_loadu_si128(reinterpret_cast<const __m128i*>(row+x-1)));
        const auto dx2=absdiff(curr,_mm_loadu_si128(reinterpret_cast<const __m128i*>(row+x-2)));
        const auto dy1=absdiff(curr,_mm_loadu_si128(reinterpret_cast<const __m128i*>(prior+x)));
        const auto dy2=absdiff(curr,_mm_loadu_si128(reinterpret_cast<const __m128i*>(prior2+x)));
        const auto h8vec=_mm_or_si128(greater(dx1,limit7),greater(dx2,limit7));
        const auto v8vec=_mm_or_si128(greater(dy1,limit7),greater(dy2,limit7));
        const unsigned hm8=static_cast<unsigned>(_mm_movemask_epi8(h8vec));
        const unsigned vm8=static_cast<unsigned>(_mm_movemask_epi8(v8vec));
        const unsigned hm7=static_cast<unsigned>(_mm_movemask_epi8(
            _mm_or_si128(greater(dx1,limit6),greater(dx2,limit7))));
        const unsigned vm7=static_cast<unsigned>(_mm_movemask_epi8(
            _mm_or_si128(greater(dy1,limit6),greater(dy2,limit7))));
        h7 += popcount16(hm7);
        if constexpr (!Multi) h8 += popcount16(hm8);
        if constexpr (Multi) {if(h7>=8)return false;}
        else {if(h8>=8)return false;}
        unsigned mask=vm7;
        while(mask) {
            const int bit=first_bit(mask);
            mask&=mask-1;
            auto& count=v7[static_cast<std::size_t>(x+bit)];
            ++count;
            if constexpr (Multi) {if(count>=8)return false;}
        }
        if constexpr (!Multi) {
            mask=vm8;
            while(mask) {
                const int bit=first_bit(mask);
                mask&=mask-1;
                if(++v8[static_cast<std::size_t>(x+bit)]>=8)return false;
            }
        }
    }
#endif
    for(;x<last;++x)if(!scalar(x))return false;
    return true;
}

inline bool single(const std::uint8_t* gray,int width,int height,int stride,
                   const QrCandidate& candidate) {
    if(!gray || width<=0 || height<=0 || stride<width || candidate.side<=0 ||
       !std::isfinite(candidate.x) || !std::isfinite(candidate.y) ||
       !std::isfinite(candidate.w) || !std::isfinite(candidate.h) ||
       candidate.x<0 || candidate.y<0 || candidate.w<=0 || candidate.h<=0 ||
       candidate.x+candidate.w>width || candidate.y+candidate.h>height ||
       candidate.w>width*0.85 || candidate.h>height*0.85)
        return false;
    const int bbox_left=static_cast<int>(std::floor(candidate.x));
    const int bbox_top=static_cast<int>(std::floor(candidate.y));
    const int bbox_right=static_cast<int>(std::ceil(candidate.x+candidate.w));
    const int bbox_bottom=static_cast<int>(std::ceil(candidate.y+candidate.h));
    const int quiet=std::max(2,static_cast<int>(std::ceil(candidate.w/candidate.side*4.0)));
    const int ring_left=std::max(0,bbox_left-quiet),ring_top=std::max(0,bbox_top-quiet);
    const int ring_right=std::min(width,bbox_right+quiet),ring_bottom=std::min(height,bbox_bottom+quiet);
    std::uint8_t ring_low=255,ring_high=0;
    for(int y=ring_top;y<ring_bottom;++y) {
        const auto* row=gray+static_cast<std::size_t>(y)*stride;
        for(int x=ring_left;x<ring_right;++x) {
            if(x>=bbox_left-2 && x<bbox_right+2 && y>=bbox_top-2 && y<bbox_bottom+2)
                continue;
            ring_low=std::min(ring_low,row[x]);ring_high=std::max(ring_high,row[x]);
        }
    }
    if(static_cast<int>(ring_high)-ring_low>=7)return false;
    const int left=std::max(0,ring_left-2),top=std::max(0,ring_top-2);
    const int right=std::min(width,ring_right+2),bottom=std::min(height,ring_bottom+2);
    std::vector<std::uint16_t> v7(static_cast<std::size_t>(width),0),
                               v8(static_cast<std::size_t>(width),0);
    for(int y=0;y<height;++y) {
        const auto* row=gray+static_cast<std::size_t>(y)*stride;
        const auto* prior=y>0?row-stride:row;
        const auto* prior2=y>1?row-2*stride:row;
        unsigned h7=0,h8=0;
        if(y<top || y>=bottom) {
            if(!scan_segment<false>(row,prior,prior2,y,0,width,h7,h8,v7,v8))return false;
        } else {
            if(!scan_segment<false>(row,prior,prior2,y,0,left,h7,h8,v7,v8) ||
               !scan_segment<false>(row,prior,prior2,y,right,width,h7,h8,v7,v8))return false;
        }
        if(h8>=8)return false;
        if(h7>=8) {
            std::uint8_t low=255,high=0;
            const auto collect=[&](int from,int to) {
                for(int x=from;x<to;++x) {low=std::min(low,row[x]);high=std::max(high,row[x]);}
            };
            if(y<top || y>=bottom)collect(0,width);
            else {collect(0,left);collect(right,width);}
            if(static_cast<int>(high)-low>=16)return false;
        }
    }
    for(int x=0;x<width;++x) {
        if(v8[static_cast<std::size_t>(x)]>=8)return false;
        if(v7[static_cast<std::size_t>(x)]<8)continue;
        std::uint8_t low=255,high=0;
        const auto collect=[&](int from,int to) {
            for(int y=from;y<to;++y) {
                const auto pixel=gray[static_cast<std::size_t>(y)*stride+x];
                low=std::min(low,pixel);high=std::max(high,pixel);
            }
        };
        if(x<left || x>=right)collect(0,height);
        else {collect(0,top);collect(bottom,height);}
        if(static_cast<int>(high)-low>=16)return false;
    }
    return true;
}

inline bool multiple(const std::uint8_t* gray,int width,int height,int stride,
                     const std::vector<QrCandidate>& candidates) {
    if(!gray || width<=0 || height<=0 || stride<width || candidates.empty())return false;
    if(candidates.size()==1)return single(gray,width,height,stride,candidates.front());
    struct Rect {int left,top,right,bottom;};
    std::vector<Rect> excluded;
    excluded.reserve(candidates.size());
    for(const auto& candidate:candidates) {
        if(candidate.side<=0 || !std::isfinite(candidate.x) || !std::isfinite(candidate.y) ||
           !std::isfinite(candidate.w) || !std::isfinite(candidate.h) ||
           candidate.x<0 || candidate.y<0 || candidate.w<=0 || candidate.h<=0 ||
           candidate.x+candidate.w>width || candidate.y+candidate.h>height ||
           candidate.w>width*0.85 || candidate.h>height*0.85)return false;
        const int x0=static_cast<int>(std::floor(candidate.x));
        const int y0=static_cast<int>(std::floor(candidate.y));
        const int x1=static_cast<int>(std::ceil(candidate.x+candidate.w));
        const int y1=static_cast<int>(std::ceil(candidate.y+candidate.h));
        const int quiet=std::max(2,static_cast<int>(std::ceil(candidate.w/candidate.side*4.0)));
        const int l=std::max(0,x0-quiet),t=std::max(0,y0-quiet);
        const int r=std::min(width,x1+quiet),b=std::min(height,y1+quiet);
        std::uint8_t low=255,high=0;
        for(int y=t;y<b;++y) {
            const auto* row=gray+static_cast<std::size_t>(y)*stride;
            for(int x=l;x<r;++x) {
                if(x>=x0-2 && x<x1+2 && y>=y0-2 && y<y1+2)continue;
                low=std::min(low,row[x]);high=std::max(high,row[x]);
            }
        }
        if(static_cast<int>(high)-low>=7)return false;
        excluded.push_back({std::max(0,l-2),std::max(0,t-2),
                            std::min(width,r+2),std::min(height,b+2)});
    }
    std::sort(excluded.begin(),excluded.end(),[](const Rect&a,const Rect&b){return a.left<b.left;});
    std::vector<std::uint16_t> vertical(static_cast<std::size_t>(width),0),dummy;
    for(int y=0;y<height;++y) {
        const auto* row=gray+static_cast<std::size_t>(y)*stride;
        const auto* prior=y>0?row-stride:row;
        const auto* prior2=y>1?row-2*stride:row;
        unsigned horizontal=0,unused=0;
        int cursor=0;
        for(const auto& box:excluded) {
            if(y<box.top || y>=box.bottom)continue;
            if(box.left>cursor && !scan_segment<true>(row,prior,prior2,y,cursor,
                    box.left,horizontal,unused,vertical,dummy))return false;
            cursor=std::max(cursor,box.right);
        }
        if(cursor<width && !scan_segment<true>(row,prior,prior2,y,cursor,
                width,horizontal,unused,vertical,dummy))return false;
    }
    return true;
}

} // namespace miraOCR::detail::qr_coverage_impl

namespace qr_detect_impl {

struct Finder {
    double x = 0, y = 0, module = 0;
    unsigned hits = 0;
};

struct BinaryImage {
    int width = 0, height = 0;
    std::vector<std::uint8_t> pixels;
    std::vector<unsigned> row_edges;
    std::vector<int> first_edge;
    std::vector<int> last_edge;

    bool black(int x, int y) const {
        return x >= 0 && y >= 0 && x < width && y < height &&
               pixels[static_cast<std::size_t>(y) * width + x] != 0;
    }
};

inline std::uint8_t global_threshold(const std::uint8_t* gray, int width, int height,
                                     int stride, int& contrast) {
    std::array<std::uint64_t, 256> histogram{};
    std::uint8_t lo = 255, hi = 0;
    std::uint64_t samples = 0;
    // L'istogramma stima soltanto la soglia; i moduli e i bordi vengono
    // sempre letti alla risoluzione piena. Sfalsare x evita alias su barre.
    for (int y = 0; y < height; y += 2) {
        const auto* row = gray + static_cast<std::size_t>(y) * stride;
        for (int x = (y/2) & 3; x < width; x += 4) {
            const auto v = row[x];
            ++histogram[v];
            ++samples;
            lo = std::min(lo, v);
            hi = std::max(hi, v);
        }
    }
    contrast = static_cast<int>(hi) - lo;
    if (contrast < 12) return lo;
    const double count = static_cast<double>(samples);
    double total = 0;
    for (int i = 0; i < 256; ++i) total += static_cast<double>(i) * histogram[i];
    double below = 0, weighted_below = 0, best_variance = -1;
    int best = (lo + hi) / 2;
    for (int i = lo; i < hi; ++i) {
        below += histogram[i];
        weighted_below += static_cast<double>(i) * histogram[i];
        if (below <= 0 || below >= count) continue;
        const double mean_below = weighted_below / below;
        const double mean_above = (total - weighted_below) / (count - below);
        const double variance = below * (count - below) *
                                (mean_below - mean_above) * (mean_below - mean_above);
        if (variance > best_variance) { best_variance = variance; best = i; }
    }
    // Otsu su due soli livelli (0/255) restituisce il livello scuro: il
    // punto medio preserva bordi antialias e una soglia utile per il locale.
    if (best <= static_cast<int>(lo) + 5)
        best = (static_cast<int>(lo) + hi) / 2;
    return static_cast<std::uint8_t>(best);
}

inline int exposure_span(const std::uint8_t* gray, int width, int height, int stride) {
    std::uint8_t lowest_highlight = 255, highest_highlight = 0;
    for (int tile_y = 0; tile_y < 4; ++tile_y) {
        const int y0 = tile_y * height / 4;
        const int y1 = (tile_y+1) * height / 4;
        for (int tile_x = 0; tile_x < 4; ++tile_x) {
            const int x0 = tile_x * width / 4;
            const int x1 = (tile_x+1) * width / 4;
            std::uint8_t highlight = 0;
            for (int y = y0; y < y1; y += 4) {
                const auto* row = gray + static_cast<std::size_t>(y) * stride;
                for (int x = x0; x < x1; x += 4)
                    highlight = std::max(highlight,row[x]);
            }
            lowest_highlight = std::min(lowest_highlight,highlight);
            highest_highlight = std::max(highest_highlight,highlight);
        }
    }
    return static_cast<int>(highest_highlight) - lowest_highlight;
}

inline bool has_high_contrast_edges(const std::uint8_t* gray, int width, int height, int stride) {
    unsigned edges = 0;
    for (int y = 2; y < height; y += 2) {
        const auto* row = gray + static_cast<std::size_t>(y) * stride;
        const auto* above = row - 2*stride;
        for (int x = 2; x < width; x += 2) {
            if (std::abs(static_cast<int>(row[x])-row[x-2]) >= 8 ||
                std::abs(static_cast<int>(row[x])-above[x]) >= 8) {
                if (++edges >= 16) return true;
            }
        }
    }
    return false;
}

inline bool has_two_dimensional_edges(const std::uint8_t* gray, int width, int height,
                                      int stride, const BinaryImage& global) {
    std::uint64_t binary_horizontal = 0, binary_vertical = 0;
    std::uint64_t raw_horizontal = 0, raw_vertical = 0;
    unsigned binary_vertical_rows = 0, raw_vertical_rows = 0;
    // Griglia 2x2: confronta pixel a distanza due per preservare anche moduli
    // di due pixel, esaminando un quarto del frame. Il frame originale resta
    // sempre usato dal rilevatore e dal campionamento dei moduli.
    for (int y = 2; y < height; y += 2) {
        const auto* row = gray + static_cast<std::size_t>(y) * stride;
        const auto* above = row - 2*stride;
        const auto* bits = global.pixels.data() + static_cast<std::size_t>(y) * width;
        const auto* bits_above = bits - 2*width;
        unsigned binary_vertical_in_row = 0, raw_vertical_in_row = 0;
        for (int x = 2; x < width; x += 2) {
            const bool strong_h = std::abs(static_cast<int>(row[x])-row[x-2]) >= 8;
            const bool strong_v = std::abs(static_cast<int>(row[x])-above[x]) >= 8;
            binary_horizontal += strong_h && (bits[x] ^ bits[x-2]);
            const bool binary_v = strong_v && (bits[x] ^ bits_above[x]);
            binary_vertical += binary_v;
            raw_horizontal += strong_h;
            raw_vertical += strong_v;
            binary_vertical_in_row += binary_v;
            raw_vertical_in_row += strong_v;
        }
        binary_vertical_rows += binary_vertical_in_row >= 4;
        raw_vertical_rows += raw_vertical_in_row >= 4;
    }
    const auto balanced = [](std::uint64_t horizontal, std::uint64_t vertical) {
        return horizontal >= 20 && vertical >= 20 &&
               std::min(horizontal,vertical) * 6 >= std::max(horizontal,vertical);
    };
    return (binary_vertical_rows >= 6 && balanced(binary_horizontal,binary_vertical)) ||
           (raw_vertical_rows >= 6 && balanced(raw_horizontal,raw_vertical));
}

inline BinaryImage binarize(const std::uint8_t* gray, int width, int height,
                           int stride, bool adaptive, int global) {
    BinaryImage out{width, height,
        std::vector<std::uint8_t>(static_cast<std::size_t>(width) * height),
        std::vector<unsigned>(height,0), std::vector<int>(height,width),
        std::vector<int>(height,0)};
    if (!adaptive) {
        for (int y = 0; y < height; ++y) {
            const auto* source = gray + static_cast<std::size_t>(y) * stride;
            auto* target = out.pixels.data() + static_cast<std::size_t>(y) * width;
            std::uint8_t previous = 0;
            for (int x = 0; x < width; ++x) {
                const std::uint8_t black = source[x] < global;
                target[x] = black;
                if (x > 0 && (black ^ previous) &&
                    (std::abs(static_cast<int>(source[x])-source[x-1]) >= 8 ||
                     (x >= 2 && std::abs(static_cast<int>(source[x])-source[x-2]) >= 8))) {
                    ++out.row_edges[y];
                    out.first_edge[y] = std::min(out.first_edge[y],x);
                    out.last_edge[y] = x;
                }
                previous = black;
            }
        }
        return out;
    }

    // La soglia locale permette ombre/illuminazione non uniforme sui frame.
    // Il pavimento globale evita di sbiancare un'area nera uniforme.
    const int radius = std::clamp(std::min(width, height) / 18, 12, 48);
    // Box filter separabile a finestra scorrevole: gli interi sono identici
    // alle quattro letture dell'integral image, con memoria O(width) invece
    // di O(width*height). La somma massima e' 97*97*255 < uint32_t.
    std::vector<std::uint32_t> column(static_cast<std::size_t>(width),0);
    int y0 = 0, y1 = std::min(height,radius+1);
    for (int yy = 0; yy < y1; ++yy) {
        const auto* source = gray+static_cast<std::size_t>(yy)*stride;
        for (int x = 0; x < width; ++x) column[static_cast<std::size_t>(x)] += source[x];
    }
    const double floor_threshold = global*0.53;
    for (int y = 0; y < height; ++y) {
        if (y > 0) {
            if (y > radius) {
                const auto* remove = gray+static_cast<std::size_t>(y-radius-1)*stride;
                for (int x = 0; x < width; ++x) column[static_cast<std::size_t>(x)] -= remove[x];
                ++y0;
            }
            if (y+radius < height) {
                const auto* add = gray+static_cast<std::size_t>(y+radius)*stride;
                for (int x = 0; x < width; ++x) column[static_cast<std::size_t>(x)] += add[x];
                ++y1;
            }
        }
        const auto* row = gray + static_cast<std::size_t>(y) * stride;
        auto* target = out.pixels.data() + static_cast<std::size_t>(y) * width;
        int x0 = 0, x1 = std::min(width,radius+1);
        std::uint32_t sum = 0;
        for (int xx = 0; xx < x1; ++xx) sum += column[static_cast<std::size_t>(xx)];
        const int span_y = y1-y0;
        for (int x = 0; x < width; ++x) {
            // Con pixel interi, p < sum/area - 3 equivale esattamente a
            // (p+3)*area < sum. Nessuna divisione in virgola mobile per pixel.
            const int area = (x1-x0)*span_y;
            const std::uint8_t black = row[x] < floor_threshold ||
                static_cast<std::uint32_t>(row[x]+3)*area < sum;
            target[x] = black;
            if (x > 0 && (black ^ target[x-1]) &&
                (std::abs(static_cast<int>(row[x])-row[x-1]) >= 8 ||
                 (x >= 2 && std::abs(static_cast<int>(row[x])-row[x-2]) >= 8))) {
                ++out.row_edges[y];
                out.first_edge[y] = std::min(out.first_edge[y],x);
                out.last_edge[y] = x;
            }
            if (x >= radius) { sum -= column[static_cast<std::size_t>(x0)]; ++x0; }
            if (x+radius+1 < width) { sum += column[static_cast<std::size_t>(x1)]; ++x1; }
        }
    }
    return out;
}

inline double ratio_error(const int* runs) {
    const int total = runs[0] + runs[1] + runs[2] + runs[3] + runs[4];
    if (total < 14) return std::numeric_limits<double>::infinity();
    const double m = total / 7.0;
    const int expected[5] = {1, 1, 3, 1, 1};
    double error = 0;
    for (int i = 0; i < 5; ++i) {
        const double normalized = std::abs(runs[i] - expected[i] * m) / (expected[i] * m);
        if (normalized > (i == 2 ? 0.48 : 0.70))
            return std::numeric_limits<double>::infinity();
        error += normalized;
    }
    return error / 5.0;
}

inline bool cross_check_vertical(const BinaryImage& image, int x, int y, double module,
                                 double& center_y, double& vertical_module) {
    if (!image.black(x,y)) return false;
    const int max_run = std::max(4, static_cast<int>(std::ceil(module * 5.0)));
    int top = y, bottom = y;
    while (top > 0 && image.black(x, top-1) && y - top < max_run*3) --top;
    while (bottom + 1 < image.height && image.black(x, bottom+1) && bottom - y < max_run*3) ++bottom;
    const int center = bottom - top + 1;
    int pos = top - 1, up_white = 0, up_black = 0;
    while (pos >= 0 && !image.black(x,pos) && up_white < max_run) { --pos; ++up_white; }
    while (pos >= 0 && image.black(x,pos) && up_black < max_run) { --pos; ++up_black; }
    pos = bottom + 1;
    int down_white = 0, down_black = 0;
    while (pos < image.height && !image.black(x,pos) && down_white < max_run) { ++pos; ++down_white; }
    while (pos < image.height && image.black(x,pos) && down_black < max_run) { ++pos; ++down_black; }
    const int runs[5] = {up_black, up_white, center, down_white, down_black};
    if (!up_black || !up_white || !down_white || !down_black || !std::isfinite(ratio_error(runs))) return false;
    vertical_module = (up_black + up_white + center + down_white + down_black) / 7.0;
    if (vertical_module < module * 0.5 || vertical_module > module * 1.8) return false;
    center_y = (top + bottom) * 0.5;
    return true;
}

inline std::vector<Finder> find_finders(const BinaryImage& image) {
    std::vector<Finder> centers;
    const int row_step = std::max(1, image.height / 500);
    std::vector<int> runs, starts;
    std::vector<std::uint8_t> colors;
    for (int y = 0; y < image.height; y += row_step) {
        // XOR tra pixel adiacenti: senza almeno otto transizioni una riga
        // non puo' contenere il profilo dei tre finder del QR.
        if (image.row_edges[y] < 8) continue;
        const int scan_start = std::max(0,image.first_edge[y]-1);
        const int scan_end = std::min(image.width,image.last_edge[y]+2);
        runs.clear(); starts.clear(); colors.clear();
        std::uint8_t color = image.pixels[static_cast<std::size_t>(y) * image.width + scan_start];
        int run_start = scan_start;
        for (int x = scan_start+1; x <= scan_end; ++x) {
            const std::uint8_t current = x < scan_end
                ? image.pixels[static_cast<std::size_t>(y) * image.width + x]
                : static_cast<std::uint8_t>(!color);
            if (x != scan_end && current == color) continue;
            starts.push_back(run_start);
            runs.push_back(x - run_start);
            colors.push_back(color);
            color = current;
            run_start = x;
        }
        for (std::size_t i = 0; i + 4 < runs.size(); ++i) {
            if (!colors[i] || !std::isfinite(ratio_error(runs.data() + i))) continue;
            const double h_module = (runs[i] + runs[i+1] + runs[i+2] + runs[i+3] + runs[i+4]) / 7.0;
            const int x = starts[i+2] + runs[i+2]/2;
            if (x <= 0 || x >= image.width-1) continue;
            double cy = 0, v_module = 0;
            if (!cross_check_vertical(image, x, y, h_module, cy, v_module)) continue;
            const double module = (h_module + v_module) * 0.5;
            Finder* cluster = nullptr;
            for (auto& found : centers) {
                const double dx = found.x - x, dy = found.y - cy;
                const double tolerance = std::max(found.module, module) * 1.8;
                if (dx*dx + dy*dy <= tolerance*tolerance &&
                    std::abs(found.module - module) <= tolerance * 0.5) {
                    cluster = &found;
                    break;
                }
            }
            if (cluster) {
                const double weight = static_cast<double>(cluster->hits);
                cluster->x = (cluster->x * weight + x) / (weight + 1);
                cluster->y = (cluster->y * weight + cy) / (weight + 1);
                cluster->module = (cluster->module * weight + module) / (weight + 1);
                ++cluster->hits;
            } else if (centers.size() < 128) {
                centers.push_back({static_cast<double>(x), cy, module, 1});
            }
        }
    }
    centers.erase(std::remove_if(centers.begin(), centers.end(), [](const Finder& f) {
        return f.hits < 2;
    }), centers.end());
    std::sort(centers.begin(), centers.end(), [](const Finder& a, const Finder& b) {
        return a.hits > b.hits;
    });
    if (centers.size() > 48) centers.resize(48);
    return centers;
}

inline bool finder_shape(const std::vector<std::uint8_t>& matrix, int side, int left, int top) {
    int errors = 0;
    for (int y = 0; y < 7; ++y) {
        for (int x = 0; x < 7; ++x) {
            const bool expected = x == 0 || y == 0 || x == 6 || y == 6 ||
                (x >= 2 && x <= 4 && y >= 2 && y <= 4);
            const bool actual = matrix[static_cast<std::size_t>(top+y) * side + left+x] != 0;
            if (expected != actual) ++errors;
        }
    }
    return errors <= 5;
}

// Percorso predittivo per una ROI che contiene un solo QR quasi frontale.
// Campiona una matrice sparsa per trovare il quadrato, quindi verifica i tre
// finder sui moduli a piena risoluzione. Un fallimento torna al detector
// completo: la via rapida non decide mai che un frame non contiene QR.
inline bool quick_square(const std::uint8_t* gray, int width, int height, int stride,
                         QrCandidate& candidate) {
    if (!gray || width < 42 || height < 42 || width > 768 || height > 768 || stride < width)
        return false;
    std::uint8_t lo = 255, hi = 0;
    for (int y = 0; y < height; y += 4) {
        const auto* row = gray + static_cast<std::size_t>(y) * stride;
        for (int x = (y/4) & 3; x < width; x += 4) {
            lo = std::min(lo,row[x]);
            hi = std::max(hi,row[x]);
        }
    }
    if (hi - lo < 18) return false;
    // Nei frame con ombra locale il fondo puo' essere una terza fascia piu'
    // chiara della quiet zone: una soglia nel terzo basso distingue i moduli
    // scuri dalle due fasce chiare senza creare un rettangolo nero unico.
    const int threshold = (static_cast<int>(lo)*13 + static_cast<int>(hi)*7) / 20;
    int x0 = width, x1 = -1, y0 = height, y1 = -1;
    const int scan_step = width >= 384 ? 4 : 2;
    for (int y = 0; y < height; y += scan_step) {
        const auto* row = gray + static_cast<std::size_t>(y) * stride;
        for (int x = (y/scan_step) & (scan_step-1); x < width; x += scan_step) {
            if (row[x] >= threshold) continue;
            x0 = std::min(x0,x); x1 = std::max(x1,x);
            y0 = std::min(y0,y); y1 = std::max(y1,y);
        }
    }
    if (x1 <= x0 || y1 <= y0) return false;
    // La griglia sfalsata può lasciare fuori 1-2 pixel dal bordo: rifinisce
    // solo quattro strisce sottili attorno al rettangolo proposto.
    const int left = std::max(0,x0-3), right = std::min(width-1,x1+3);
    const int top = std::max(0,y0-3), bottom = std::min(height-1,y1+3);
    for (int y = top; y <= bottom; ++y) {
        const auto* row = gray + static_cast<std::size_t>(y) * stride;
        for (int x = left; x <= std::min(right,x0+2); ++x)
            if (row[x] < threshold) x0 = std::min(x0,x);
        for (int x = std::max(left,x1-2); x <= right; ++x)
            if (row[x] < threshold) x1 = std::max(x1,x);
    }
    for (int y = top; y <= std::min(bottom,y0+2); ++y) {
        const auto* row = gray + static_cast<std::size_t>(y) * stride;
        for (int x = x0; x <= x1; ++x)
            if (row[x] < threshold) y0 = std::min(y0,y);
    }
    for (int y = std::max(top,y1-2); y <= bottom; ++y) {
        const auto* row = gray + static_cast<std::size_t>(y) * stride;
        for (int x = x0; x <= x1; ++x)
            if (row[x] < threshold) y1 = std::max(y1,y);
    }
    const int box_width = x1-x0+1, box_height = y1-y0+1;
    if (box_width < 42 || box_height < 42 ||
        std::abs(box_width-box_height) > std::max(3,box_width/10)) return false;
    const int probe_y = std::min(y1,y0+1);
    const auto* probe = gray + static_cast<std::size_t>(probe_y) * stride;
    int run = 0;
    while (x0+run <= x1 && probe[x0+run] < threshold) ++run;
    if (run < 14 || x0+run > x1) return false;
    const int module = static_cast<int>(std::lround(run / 7.0));
    if (module < 2 || std::abs(run - 7*module) > std::max(1,module/3)) return false;
    const int estimated_side = static_cast<int>(std::lround(box_width / static_cast<double>(module)));
    const int version = static_cast<int>(std::lround((estimated_side-17) / 4.0));
    if (version < 1 || version > 40) return false;
    const int side = 17 + 4*version;
    if (std::abs(box_width - side*module) > std::max(2,module/2) ||
        std::abs(box_height - side*module) > std::max(2,module/2)) return false;
    std::vector<std::uint8_t> modules(static_cast<std::size_t>(side) * side);
    for (int r = 0; r < side; ++r) {
        const int py = y0 + r*module + module/2;
        if (py >= height) return false;
        const auto* row = gray + static_cast<std::size_t>(py) * stride;
        for (int c = 0; c < side; ++c) {
            const int px = x0 + c*module + module/2;
            if (px >= width) return false;
            modules[static_cast<std::size_t>(r)*side+c] = row[px] < threshold;
        }
    }
    for (int turn = 0; turn < 4; ++turn) {
        if (finder_shape(modules,side,0,0) &&
            finder_shape(modules,side,side-7,0) &&
            finder_shape(modules,side,0,side-7)) {
            candidate.modules = std::move(modules);
            candidate.side = side;
            candidate.x = x0; candidate.y = y0;
            candidate.w = box_width; candidate.h = box_height;
            return true;
        }
        std::vector<std::uint8_t> rotated(modules.size());
        for (int r = 0; r < side; ++r)
            for (int c = 0; c < side; ++c)
                rotated[static_cast<std::size_t>(r)*side+c] =
                    modules[static_cast<std::size_t>(side-1-c)*side+r];
        modules.swap(rotated);
    }
    return false;
}

inline bool sample(const BinaryImage& image, const Finder& tl, const Finder& tr,
                   const Finder& bl, int side, QrCandidate& candidate) {
    if (side < 21 || side > 177 || (side - 21) % 4) return false;
    const double span = side - 7.0;
    const double dx1 = (tr.x - tl.x) / span, dy1 = (tr.y - tl.y) / span;
    const double dx2 = (bl.x - tl.x) / span, dy2 = (bl.y - tl.y) / span;
    candidate.modules.assign(static_cast<std::size_t>(side) * side, 0);
    candidate.side = side;
    const int radius = std::min(2, std::max(0, static_cast<int>(std::floor((tl.module+tr.module+bl.module) / 3.0 * 0.15))));
    for (int my = 0; my < side; ++my) {
        for (int mx = 0; mx < side; ++mx) {
            const double px = tl.x + (mx - 3.0) * dx1 + (my - 3.0) * dx2;
            const double py = tl.y + (mx - 3.0) * dy1 + (my - 3.0) * dy2;
            const int x = static_cast<int>(std::round(px)), y = static_cast<int>(std::round(py));
            if (x < radius || y < radius || x >= image.width-radius || y >= image.height-radius)
                return false;
            int votes = 0, count = 0;
            for (int yy = y-radius; yy <= y+radius; ++yy)
                for (int xx = x-radius; xx <= x+radius; ++xx) {
                    votes += image.black(xx,yy);
                    ++count;
                }
            candidate.modules[static_cast<std::size_t>(my) * side + mx] = votes * 2 >= count;
        }
    }
    if (!finder_shape(candidate.modules, side, 0, 0) ||
        !finder_shape(candidate.modules, side, side-7, 0) ||
        !finder_shape(candidate.modules, side, 0, side-7)) return false;

    // Assegnazione affine dei quattro bordi esterni del simbolo.
    const std::array<std::array<double,2>,4> corners = {{{-3.5,-3.5},
        {side-3.5,-3.5}, {side-3.5,side-3.5}, {-3.5,side-3.5}}};
    double min_x = image.width, min_y = image.height, max_x = 0, max_y = 0;
    for (const auto& c : corners) {
        const double px = tl.x + c[0]*dx1 + c[1]*dx2;
        const double py = tl.y + c[0]*dy1 + c[1]*dy2;
        min_x = std::min(min_x,px); min_y = std::min(min_y,py);
        max_x = std::max(max_x,px); max_y = std::max(max_y,py);
    }
    candidate.x = std::clamp(min_x, 0.0, static_cast<double>(image.width));
    candidate.y = std::clamp(min_y, 0.0, static_cast<double>(image.height));
    candidate.w = std::clamp(max_x, 0.0, static_cast<double>(image.width)) - candidate.x;
    candidate.h = std::clamp(max_y, 0.0, static_cast<double>(image.height)) - candidate.y;
    return candidate.w > 0 && candidate.h > 0;
}

inline bool sample_bilinear(const BinaryImage& image, const Finder& tl, const Finder& tr,
                            const Finder& bl, int side, double bend_x, double bend_y,
                            int radius, QrCandidate& candidate) {
    if (side < 21 || side > 177 || (side-21)%4) return false;
    const double span = side-7.0;
    const double dx1 = (tr.x-tl.x)/span, dy1 = (tr.y-tl.y)/span;
    const double dx2 = (bl.x-tl.x)/span, dy2 = (bl.y-tl.y)/span;
    const auto project = [&](double mx, double my) {
        const double u = (mx-3.0)/span, v = (my-3.0)/span;
        return std::array<double,2>{tl.x+(mx-3.0)*dx1+(my-3.0)*dx2+u*v*bend_x,
                                    tl.y+(mx-3.0)*dy1+(my-3.0)*dy2+u*v*bend_y};
    };
    candidate.modules.assign(static_cast<std::size_t>(side)*side,0);
    candidate.side = side;
    for (int my = 0; my < side; ++my)
        for (int mx = 0; mx < side; ++mx) {
            const auto p = project(mx,my);
            const int x = static_cast<int>(std::round(p[0]));
            const int y = static_cast<int>(std::round(p[1]));
            if (x < radius || y < radius || x >= image.width-radius || y >= image.height-radius)
                return false;
            int votes = 0, count = 0;
            for (int yy = y-radius; yy <= y+radius; ++yy)
                for (int xx = x-radius; xx <= x+radius; ++xx) {
                    votes += image.black(xx,yy);
                    ++count;
                }
            candidate.modules[static_cast<std::size_t>(my)*side+mx] = votes*2 >= count;
        }
    if (!finder_shape(candidate.modules,side,0,0) ||
        !finder_shape(candidate.modules,side,side-7,0) ||
        !finder_shape(candidate.modules,side,0,side-7)) return false;
    const std::array<std::array<double,2>,4> corners = {{{-3.5,-3.5},
        {side-3.5,-3.5},{side-3.5,side-3.5},{-3.5,side-3.5}}};
    double min_x=image.width,min_y=image.height,max_x=0,max_y=0;
    for (const auto& c:corners) {
        const auto p = project(c[0],c[1]);
        min_x=std::min(min_x,p[0]);min_y=std::min(min_y,p[1]);
        max_x=std::max(max_x,p[0]);max_y=std::max(max_y,p[1]);
    }
    candidate.x=std::clamp(min_x,0.0,static_cast<double>(image.width));
    candidate.y=std::clamp(min_y,0.0,static_cast<double>(image.height));
    candidate.w=std::clamp(max_x,0.0,static_cast<double>(image.width))-candidate.x;
    candidate.h=std::clamp(max_y,0.0,static_cast<double>(image.height))-candidate.y;
    return candidate.w>0 && candidate.h>0;
}

inline bool sample_projective(const BinaryImage& image, const Finder& tl,
                              const Finder& tr, const Finder& bl, int side,
                              double bend_x, double bend_y, bool repair_finders,
                              QrCandidate& candidate) {
    if (side < 21 || side > 177 || (side-21)%4) return false;
    const double br_x=tr.x+bl.x-tl.x+bend_x,br_y=tr.y+bl.y-tl.y+bend_y;
    const double dx1=tr.x-br_x,dx2=bl.x-br_x,dx3=tl.x-tr.x+br_x-bl.x;
    const double dy1=tr.y-br_y,dy2=bl.y-br_y,dy3=tl.y-tr.y+br_y-bl.y;
    const double det=dx1*dy2-dx2*dy1;
    if (std::abs(det)<1e-8) return false;
    const double g=(dx3*dy2-dx2*dy3)/det;
    const double h=(dx1*dy3-dx3*dy1)/det;
    const double a=tr.x-tl.x+g*tr.x,b=bl.x-tl.x+h*bl.x,c=tl.x;
    const double d=tr.y-tl.y+g*tr.y,e=bl.y-tl.y+h*bl.y,f=tl.y;
    const double span=side-7.0;
    const auto project=[&](double mx,double my) {
        const double u=(mx-3.0)/span,v=(my-3.0)/span;
        const double denom=g*u+h*v+1.0;
        return std::array<double,3>{(a*u+b*v+c)/denom,(d*u+e*v+f)/denom,denom};
    };
    candidate.modules.assign(static_cast<std::size_t>(side)*side,0);
    candidate.side=side;
    for (int my=0;my<side;++my) for(int mx=0;mx<side;++mx) {
        const auto p=project(mx,my);
        if (std::abs(p[2])<1e-8 || !std::isfinite(p[0]) || !std::isfinite(p[1]) ||
            p[0]<=-0.5 || p[1]<=-0.5 ||
            p[0]>=image.width-0.5 || p[1]>=image.height-0.5) return false;
        const int px=static_cast<int>(std::round(p[0]));
        const int py=static_cast<int>(std::round(p[1]));
        candidate.modules[static_cast<std::size_t>(my)*side+mx]=image.black(px,py);
    }
    if (repair_finders) {
        const int corners[3][2]={{0,0},{0,side-7},{side-7,0}};
        for(const auto& corner:corners)
            for(int y=0;y<7;++y)for(int x=0;x<7;++x) {
                const bool expected=x==0||x==6||y==0||y==6||
                    (x>=2&&x<=4&&y>=2&&y<=4);
                candidate.modules[static_cast<std::size_t>(corner[0]+y)*side+corner[1]+x]=expected;
            }
    }
    if (!finder_shape(candidate.modules,side,0,0) ||
        !finder_shape(candidate.modules,side,side-7,0) ||
        !finder_shape(candidate.modules,side,0,side-7)) return false;
    const std::array<std::array<double,2>,4> corners = {{{-3.5,-3.5},
        {side-3.5,-3.5},{side-3.5,side-3.5},{-3.5,side-3.5}}};
    double min_x=image.width,min_y=image.height,max_x=0,max_y=0;
    for (const auto& corner:corners) {
        const auto p=project(corner[0],corner[1]);
        if (std::abs(p[2])<1e-8) return false;
        min_x=std::min(min_x,p[0]);min_y=std::min(min_y,p[1]);
        max_x=std::max(max_x,p[0]);max_y=std::max(max_y,p[1]);
    }
    candidate.x=std::clamp(min_x,0.0,static_cast<double>(image.width));
    candidate.y=std::clamp(min_y,0.0,static_cast<double>(image.height));
    candidate.w=std::clamp(max_x,0.0,static_cast<double>(image.width))-candidate.x;
    candidate.h=std::clamp(max_y,0.0,static_cast<double>(image.height))-candidate.y;
    return candidate.w>0&&candidate.h>0;
}

// Sparse QR format symbols rank geometric hypotheses before full matrix
// sampling. All hypotheses still pass through the original RS decoder when
// earlier proposals fail; no format score is used as an acceptance test.
inline unsigned projective_format_score(const BinaryImage& image, const Finder& tl,
                                        const Finder& tr, const Finder& bl, int side,
                                        double bend_x, double bend_y) {
    constexpr unsigned invalid=255;
    if (side<21 || side>177 || (side-21)%4) return invalid;
    const double br_x=tr.x+bl.x-tl.x+bend_x,br_y=tr.y+bl.y-tl.y+bend_y;
    const double dx1=tr.x-br_x,dx2=bl.x-br_x,dx3=tl.x-tr.x+br_x-bl.x;
    const double dy1=tr.y-br_y,dy2=bl.y-br_y,dy3=tl.y-tr.y+br_y-bl.y;
    const double det=dx1*dy2-dx2*dy1;
    if (std::abs(det)<1e-8) return invalid;
    const double g=(dx3*dy2-dx2*dy3)/det;
    const double h=(dx1*dy3-dx3*dy1)/det;
    const double a=tr.x-tl.x+g*tr.x,b=bl.x-tl.x+h*bl.x,c=tl.x;
    const double d=tr.y-tl.y+g*tr.y,e=bl.y-tl.y+h*bl.y,f=tl.y;
    const double span=side-7.0;
    int format_a=0,format_b=0;
    bool valid=true;
    const auto sample=[&](int mx,int my,int bit,int& format) {
        const double u=(mx-3.0)/span,v=(my-3.0)/span;
        const double denom=g*u+h*v+1.0;
        if(std::abs(denom)<1e-8) {valid=false;return;}
        const double projected_x=(a*u+b*v+c)/denom;
        const double projected_y=(d*u+e*v+f)/denom;
        if(!std::isfinite(projected_x)||!std::isfinite(projected_y)||
           projected_x<=-0.5||projected_y<=-0.5||
           projected_x>=image.width-0.5||projected_y>=image.height-0.5) {
            valid=false;return;
        }
        const int px=static_cast<int>(std::round(projected_x));
        const int py=static_cast<int>(std::round(projected_y));
        format|=static_cast<int>(image.black(px,py))<<bit;
    };
    for(int i=0;i<=5;++i)sample(8,i,i,format_a);
    sample(8,7,6,format_a);sample(8,8,7,format_a);sample(7,8,8,format_a);
    for(int i=9;i<15;++i)sample(14-i,8,i,format_a);
    for(int i=0;i<8;++i)sample(side-1-i,8,i,format_b);
    for(int i=8;i<15;++i)sample(8,side-15+i,i,format_b);
    if(!valid)return invalid;
    static const std::array<int,32> format_codes=[] {
        std::array<int,32> codes{};
        for(int data=0;data<32;++data) {
            int bits=data<<10;
            for(int i=14;i>=10;--i)
                if((bits>>i)&1)bits^=0x537<<(i-10);
            codes[static_cast<std::size_t>(data)]=((data<<10)|bits)^0x5412;
        }
        return codes;
    }();
    unsigned best=invalid;
    for(int code:format_codes) {
        unsigned difference_a=static_cast<unsigned>(format_a^code);
        unsigned difference_b=static_cast<unsigned>(format_b^code);
        unsigned distance_a=0,distance_b=0;
        while(difference_a){difference_a&=difference_a-1;++distance_a;}
        while(difference_b){difference_b&=difference_b-1;++distance_b;}
        const unsigned low=std::min(distance_a,distance_b);
        const unsigned high=std::max(distance_a,distance_b);
        best=std::min(best,low*16+high);
    }
    return best;
}

inline double box_iou(const QrCandidate& a, const QrCandidate& b) {
    const double w = std::max(0.0, std::min(a.x+a.w,b.x+b.w)-std::max(a.x,b.x));
    const double h = std::max(0.0, std::min(a.y+a.h,b.y+b.h)-std::max(a.y,b.y));
    const double inter = w*h, uni = a.w*a.h + b.w*b.h - inter;
    return uni > 0 ? inter/uni : 0;
}

struct PixelRect { int x = 0, y = 0, w = 0, h = 0; };

inline bool has_uncovered_two_dimensional_edges(const std::uint8_t* gray, int width, int height,
                                                 int stride, const std::vector<QrCandidate>& covered,
                                                 PixelRect* region = nullptr) {
    struct Interval { int first, last; };
    struct Tile { unsigned horizontal = 0, vertical = 0; std::uint16_t vertical_rows = 0; };
    std::vector<Interval> excluded;
    excluded.reserve(covered.size());
    constexpr int tile_side = 32;
    const int tiles_x = (width + tile_side-1)/tile_side;
    const int tiles_y = (height + tile_side-1)/tile_side;
    std::vector<Tile> tiles(static_cast<std::size_t>(tiles_x)*tiles_y);
    if (covered.empty()) {
        for (int y = 4; y < height; y += 4) {
            const auto* row = gray + static_cast<std::size_t>(y) * stride;
            const auto* above = row - 4*stride;
            for (int x = 4; x < width; x += 4) {
                const bool edge_h = std::abs(static_cast<int>(row[x])-row[x-4]) >= 8;
                const bool edge_v = std::abs(static_cast<int>(row[x])-above[x]) >= 8;
                if (!edge_h && !edge_v) continue;
                auto& tile = tiles[static_cast<std::size_t>(y/tile_side)*tiles_x + x/tile_side];
                tile.horizontal += edge_h;
                tile.vertical += edge_v;
                if (edge_v) tile.vertical_rows |= static_cast<std::uint16_t>(1u << ((y%tile_side)/2));
            }
        }
    } else {
    for (int y = 2; y < height; y += 2) {
        excluded.clear();
        for (const auto& code : covered) {
            if (y < code.y-4 || y > code.y+code.h+4) continue;
            excluded.push_back({std::max(0,static_cast<int>(std::floor(code.x))-4),
                                std::min(width,static_cast<int>(std::ceil(code.x+code.w))+4)});
        }
        const auto* row = gray + static_cast<std::size_t>(y) * stride;
        const auto* above = row - 2*stride;
        for (int x = 2; x < width; x += 2) {
            bool inside = false;
            for (const auto& box : excluded)
                if (x >= box.first && x <= box.last) { inside = true; break; }
            if (inside) continue;
            const bool edge_h = std::abs(static_cast<int>(row[x])-row[x-2]) >= 8;
            const bool edge_v = std::abs(static_cast<int>(row[x])-above[x]) >= 8;
            if (!edge_h && !edge_v) continue;
            auto& tile = tiles[static_cast<std::size_t>(y/tile_side)*tiles_x + x/tile_side];
            tile.horizontal += edge_h;
            tile.vertical += edge_v;
            if (edge_v) tile.vertical_rows |= static_cast<std::uint16_t>(1u << ((y%tile_side)/2));
        }
    }
    }
    unsigned qualified = 0;
    int first_tx = tiles_x, first_ty = tiles_y, last_tx = -1, last_ty = -1;
    for (int ty = 0; ty < tiles_y; ++ty) for (int tx = 0; tx < tiles_x; ++tx) {
        const auto& tile = tiles[static_cast<std::size_t>(ty)*tiles_x+tx];
        const unsigned min_edges = 6u;
        if (tile.horizontal < min_edges || tile.vertical < min_edges ||
            std::min(tile.horizontal,tile.vertical)*4 < std::max(tile.horizontal,tile.vertical))
            continue;
        std::uint16_t rows = tile.vertical_rows;
        unsigned rows_with_edges = 0;
        while (rows) { rows &= static_cast<std::uint16_t>(rows-1); ++rows_with_edges; }
        if (rows_with_edges < 3u) continue;
        ++qualified;
        if (!region && qualified >= 2) return true;
        first_tx = std::min(first_tx,tx); last_tx = std::max(last_tx,tx);
        first_ty = std::min(first_ty,ty); last_ty = std::max(last_ty,ty);
    }
    if (qualified < 2) return false;
    if (region) {
        const int pad = tile_side * 2;
        const int left = std::max(0,first_tx*tile_side-pad);
        const int top = std::max(0,first_ty*tile_side-pad);
        const int right = std::min(width,(last_tx+1)*tile_side+pad);
        const int bottom = std::min(height,(last_ty+1)*tile_side+pad);
        *region = {left,top,right-left,bottom-top};
    }
    return true;
}

inline std::vector<QrCandidate> candidates_from_image(const BinaryImage& image, unsigned max_candidates) {
    std::vector<QrCandidate> out;
    const auto finders = find_finders(image);
    if (finders.size() < 3) return out;
    for (std::size_t a = 0; a < finders.size() && out.size() < max_candidates; ++a) {
        for (std::size_t b = 0; b < finders.size() && out.size() < max_candidates; ++b) {
            if (a == b) continue;
            for (std::size_t c = b+1; c < finders.size() && out.size() < max_candidates; ++c) {
                if (a == c) continue;
                const auto& tl = finders[a];
                const Finder *tr = &finders[b], *bl = &finders[c];
                double dx1 = tr->x-tl.x, dy1 = tr->y-tl.y;
                double dx2 = bl->x-tl.x, dy2 = bl->y-tl.y;
                const double d1 = std::hypot(dx1,dy1), d2 = std::hypot(dx2,dy2);
                if (d1 < 10 || d2 < 10 || d1/d2 < 0.62 || d1/d2 > 1.62) continue;
                const double dot = (dx1*dx2 + dy1*dy2)/(d1*d2);
                if (std::abs(dot) > 0.36) continue;
                if (dx1*dy2 - dy1*dx2 < 0) {
                    std::swap(tr,bl);
                    std::swap(dx1,dx2); std::swap(dy1,dy2);
                }
                const double pitch = (tl.module + tr->module + bl->module)/3.0;
                if (pitch < 1.4) continue;
                const double estimated = (d1 + d2)/(2*pitch) + 7.0;
                const int version = std::clamp(static_cast<int>(std::round((estimated-21)/4)) + 1, 1, 40);
                for (int delta : {0,-1,1}) {
                    const int trial = version + delta;
                    if (trial < 1 || trial > 40 || out.size() >= max_candidates) continue;
                    const int side = 17 + 4*trial;
                    if (std::abs(side-estimated) > std::max(6.0, estimated*0.18)) continue;
                    QrCandidate candidate;
                    if (!sample(image,tl,*tr,*bl,side,candidate)) continue;
                    bool duplicate = false;
                    for (const auto& existing : out)
                        if (existing.side == candidate.side && box_iou(existing,candidate) > 0.88) {
                            duplicate = true; break;
                        }
                    if (!duplicate) out.push_back(std::move(candidate));
                }
            }
        }
    }
    return out;
}

} // namespace qr_detect_impl

// Predittore a costo costante: incrocia transizioni di luminanza forti su
// poche righe e colonne. Se falso la scansione completa rimane il fallback;
// non e' un giudizio di assenza QR, solo una priorita' di scheduling.
inline bool quick_qr_hint(const std::uint8_t* gray, int width, int height, int stride) {
    if (!gray || width < 42 || height < 42 || width > 768 || height > 768 || stride < width)
        return false;
    const int rows[3] = {height/4,height/2,(3*height)/4};
    const int cols[3] = {width/4,width/2,(3*width)/4};
    bool horizontal = false, vertical = false;
    for (int y : rows) {
        const auto* row = gray + static_cast<std::size_t>(y)*stride;
        unsigned edges = 0;
        for (int x = 1; x < width; ++x)
            edges += std::abs(static_cast<int>(row[x])-row[x-1]) >= 8;
        horizontal |= edges >= 8;
    }
    if (!horizontal) return false;
    for (int x : cols) {
        unsigned edges = 0;
        int previous = gray[x];
        for (int y = 1; y < height; ++y) {
            const int current = gray[static_cast<std::size_t>(y)*stride+x];
            edges += std::abs(current-previous) >= 8;
            previous = current;
        }
        vertical |= edges >= 8;
    }
    return vertical;
}

// Predittore di finder sulle scanline: confronta i cinque run 1:1:3:1:1 e
// conferma lo stesso profilo sulla colonna. Un false non esclude un QR fuori
// dalle scanline scelte; la ricerca completa resta il fallback.
inline bool quick_finder_ratio_hint(const std::uint8_t* gray, int width, int height, int stride) {
    if (!gray || width < 42 || height < 42 || width > 768 || height > 768 || stride < width)
        return false;
    const int rows[5] = {height/6,height/4,height/2,(2*height)/3,(5*height)/6};
    for (int y : rows) {
        const auto* row = gray+static_cast<std::size_t>(y)*stride;
        std::uint8_t lo = 255, hi = 0;
        for (int x = 0; x < width; x += 4) {
            lo = std::min(lo,row[x]); hi = std::max(hi,row[x]);
        }
        if (hi-lo < 18) continue;
        const int threshold = (static_cast<int>(lo)*13+static_cast<int>(hi)*7)/20;
        int widths[5] = {}, starts[5] = {};
        std::uint8_t colors[5] = {};
        int filled = 0;
        int begin = 0;
        std::uint8_t color = row[0] < threshold;
        const auto append_run = [&](int length, int start, std::uint8_t shade,
                                    int (&w)[5], int (&s)[5], std::uint8_t (&c)[5], int& count) {
            if (count < 5) {
                w[count] = length; s[count] = start; c[count] = shade; ++count;
            } else {
                for (int k = 0; k < 4; ++k) { w[k] = w[k+1]; s[k] = s[k+1]; c[k] = c[k+1]; }
                w[4] = length; s[4] = start; c[4] = shade;
            }
        };
        for (int x = 1; x <= width; ++x) {
            const auto next = x < width ? static_cast<std::uint8_t>(row[x] < threshold)
                                        : static_cast<std::uint8_t>(!color);
            if (x != width && next == color) continue;
            append_run(x-begin,begin,color,widths,starts,colors,filled);
            begin = x; color = next;
            if (filled < 5 || !colors[0] || !std::isfinite(qr_detect_impl::ratio_error(widths)))
                continue;
            const double module = (widths[0]+widths[1]+widths[2]+widths[3]+widths[4])/7.0;
            const int cx = starts[2]+widths[2]/2;
            if (cx < 0 || cx >= width || row[cx] >= threshold) continue;
            const int max_run = std::max(4,static_cast<int>(std::ceil(module*5)));
            int top = y, bottom = y;
            while (top > 0 && gray[static_cast<std::size_t>(top-1)*stride+cx] < threshold && y-top < max_run*3) --top;
            while (bottom+1 < height && gray[static_cast<std::size_t>(bottom+1)*stride+cx] < threshold && bottom-y < max_run*3) ++bottom;
            int cursor = top-1, upper_white = 0, upper_black = 0;
            while (cursor >= 0 && gray[static_cast<std::size_t>(cursor)*stride+cx] >= threshold && upper_white < max_run) { --cursor; ++upper_white; }
            while (cursor >= 0 && gray[static_cast<std::size_t>(cursor)*stride+cx] < threshold && upper_black < max_run) { --cursor; ++upper_black; }
            cursor = bottom+1;
            int lower_white = 0, lower_black = 0;
            while (cursor < height && gray[static_cast<std::size_t>(cursor)*stride+cx] >= threshold && lower_white < max_run) { ++cursor; ++lower_white; }
            while (cursor < height && gray[static_cast<std::size_t>(cursor)*stride+cx] < threshold && lower_black < max_run) { ++cursor; ++lower_black; }
            const int vertical[5] = {upper_black,upper_white,bottom-top+1,lower_white,lower_black};
            if (upper_black && upper_white && lower_white && lower_black &&
                std::isfinite(qr_detect_impl::ratio_error(vertical))) return true;
        }
    }
    return false;
}

// Hint per la ricerca multipla: matrice grossolana 32x32 di transizioni XOR
// binarie con salto di luminanza reale. Non esclude definitivamente il QR:
// un false manda il chiamante al detector completo.
inline bool quick_any_qr_hint(const std::uint8_t* gray, int width, int height, int stride) {
    if (!gray || width < 42 || height < 42 || stride < width) return false;
    if (width <= 768 && height <= 768)
        return quick_qr_hint(gray,width,height,stride);
    if (width > 2048 || height > 2048) return true;
    std::uint8_t lo = 255, hi = 0;
    for (int y = 0; y < height; y += 16) {
        const auto* row = gray+static_cast<std::size_t>(y)*stride;
        for (int x = (y/16)&15; x < width; x += 16) {
            lo = std::min(lo,row[x]); hi = std::max(hi,row[x]);
        }
    }
    if (hi-lo < 12) return false;
    const int threshold = (static_cast<int>(lo)+hi)/2;
    const int sample_step = width >= 800 ? 8 : 4;
    const int tile_side = sample_step * 8;
    const int tiles_x = (width+tile_side-1)/tile_side;
    const int tiles_y = (height+tile_side-1)/tile_side;
    struct Tile { std::uint8_t h = 0, v = 0, rows = 0, columns = 0; };
    std::vector<Tile> tiles(static_cast<std::size_t>(tiles_x)*tiles_y);
    for (int y = sample_step; y < height; y += sample_step) {
        const auto* row = gray+static_cast<std::size_t>(y)*stride;
        const auto* above = row-sample_step*stride;
        for (int x = sample_step; x < width; x += sample_step) {
            const auto curr = row[x];
            const bool edge_h = std::abs(static_cast<int>(curr)-row[x-sample_step]) >= 8 &&
                ((curr < threshold) ^ (row[x-sample_step] < threshold));
            const bool edge_v = std::abs(static_cast<int>(curr)-above[x]) >= 8 &&
                ((curr < threshold) ^ (above[x] < threshold));
            if (!edge_h && !edge_v) continue;
            auto& tile = tiles[static_cast<std::size_t>(y/tile_side)*tiles_x+x/tile_side];
            tile.h += edge_h; tile.v += edge_v;
            if (edge_v) tile.rows |= static_cast<std::uint8_t>(1u << ((y%tile_side)/sample_step));
            if (edge_h) tile.columns |= static_cast<std::uint8_t>(1u << ((x%tile_side)/sample_step));
        }
    }
    unsigned qualified = 0;
    for (const auto& tile : tiles) {
        if (tile.h < 3 || tile.v < 3 ||
            std::min(tile.h,tile.v)*3 < std::max(tile.h,tile.v)) continue;
        std::uint8_t rows = tile.rows, columns = tile.columns;
        unsigned rows_with_edges = 0, columns_with_edges = 0;
        while (rows) { rows &= static_cast<std::uint8_t>(rows-1); ++rows_with_edges; }
        while (columns) { columns &= static_cast<std::uint8_t>(columns-1); ++columns_with_edges; }
        if (rows_with_edges >= 2 && columns_with_edges >= 2 && ++qualified >= 2) return true;
    }
    return false;
}

// Certificato negativo esatto per il detector completo: find_finders() usa
// soltanto righe con almeno otto row_edges; ogni row_edge richiede un salto
// RAW >=8 a distanza uno O due pixel. Se nessuna riga raggiunge otto salti,
// ne' la soglia globale ne' quella adattiva possono produrre un finder.
// I candidati quick_square validati dal decoder restano una corsia separata.
inline bool has_possible_qr_row_edges(const std::uint8_t* gray, int width, int height, int stride) {
    if (!gray || width < 3 || height <= 0 || stride < width) return false;
    const int row_step = std::max(1,height/500);
    for (int y = 0; y < height; y += row_step) {
        const auto* row = gray+static_cast<std::size_t>(y)*stride;
        unsigned edges = std::abs(static_cast<int>(row[1])-row[0]) >= 8;
        int x = 2;
#if defined(__SSE2__) || defined(_M_X64)
        const __m128i sign = _mm_set1_epi8(static_cast<char>(0x80));
        const __m128i limit = _mm_set1_epi8(static_cast<char>(7 ^ 0x80));
        for (; x+16 <= width; x += 16) {
            const __m128i current = _mm_loadu_si128(reinterpret_cast<const __m128i*>(row+x));
            const __m128i prior1 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(row+x-1));
            const __m128i prior2 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(row+x-2));
            const __m128i diff1 = _mm_max_epu8(_mm_subs_epu8(current,prior1),
                                               _mm_subs_epu8(prior1,current));
            const __m128i diff2 = _mm_max_epu8(_mm_subs_epu8(current,prior2),
                                               _mm_subs_epu8(prior2,current));
            const __m128i diff = _mm_max_epu8(diff1,diff2);
            unsigned mask = static_cast<unsigned>(_mm_movemask_epi8(
                _mm_cmpgt_epi8(_mm_xor_si128(diff,sign),limit)));
            while (mask) { mask &= mask-1; if (++edges >= 8) return true; }
        }
#endif
        for (; x < width; ++x) {
            edges += std::abs(static_cast<int>(row[x])-row[x-1]) >= 8 ||
                     std::abs(static_cast<int>(row[x])-row[x-2]) >= 8;
            if (edges >= 8) return true;
        }
    }
    return false;
}

// Certifica che fuori dal QR gia' validato non resta un bordo con il salto
// minimo dei detector: lineare >=7 (x/y-1) e QR >=8 (x/y-1 o x/y-2).
// Serve soltanto alla corsia multi
// di una ROI con un QR: se dubbio, il chiamante esegue la ricerca completa.
inline bool quick_qr_covers_all_edges(const std::uint8_t* gray, int width, int height,
                                      int stride, const QrCandidate& candidate) {
    return qr_coverage_impl::single(gray,width,height,stride,candidate);
}

// Certificato per ROI compatta: la matrice dei moduli predice i pixel del QR.
// Qualsiasi residuo nell'area del simbolo, quiet zone non uniforme o possibile
// codice nel frame con il QR mascherato porta al percorso completo.
template <typename MayLinear>
inline bool quick_qr_covers_all_supported_codes(const std::uint8_t* gray,
                                                 int width, int height, int stride,
                                                 const QrCandidate& candidate,
                                                 MayLinear&& may_linear) {
    if (!gray || width < 42 || height < 42 || width > 320 || height > 320 ||
        stride < width || candidate.side < 21 || candidate.modules.size() !=
            static_cast<std::size_t>(candidate.side)*candidate.side) return false;
    const double pitch_x = candidate.w/candidate.side;
    const double pitch_y = candidate.h/candidate.side;
    if (pitch_x < 2 || pitch_y < 2 || std::abs(pitch_x-pitch_y) > pitch_x*0.15)
        return false;
    const int left = static_cast<int>(std::round(candidate.x));
    const int top = static_cast<int>(std::round(candidate.y));
    const int right = static_cast<int>(std::round(candidate.x+candidate.w));
    const int bottom = static_cast<int>(std::round(candidate.y+candidate.h));
    const int quiet = static_cast<int>(std::ceil(4*std::max(pitch_x,pitch_y)));
    if (left-quiet < 0 || top-quiet < 0 || right+quiet > width || bottom+quiet > height)
        return false;
    std::uint8_t ring_low = 255, ring_high = 0;
    for (int y = top-quiet; y < bottom+quiet; ++y) {
        const auto* row = gray+static_cast<std::size_t>(y)*stride;
        for (int x = left-quiet; x < right+quiet; ++x) {
            if (x >= left && x < right && y >= top && y < bottom) continue;
            ring_low = std::min(ring_low,row[x]); ring_high = std::max(ring_high,row[x]);
        }
    }
    if (static_cast<int>(ring_high)-ring_low >= 7) return false;
    std::uint8_t dark_low = 255, dark_high = 0, light_low = 255, light_high = 0;
    for (int r = 0; r < candidate.side; ++r)
        for (int c = 0; c < candidate.side; ++c) {
            const int x = static_cast<int>(std::floor(candidate.x+(c+0.5)*pitch_x));
            const int y = static_cast<int>(std::floor(candidate.y+(r+0.5)*pitch_y));
            if (x < 0 || y < 0 || x >= width || y >= height) return false;
            const auto pixel = gray[static_cast<std::size_t>(y)*stride+x];
            if (candidate.modules[static_cast<std::size_t>(r)*candidate.side+c]) {
                dark_low = std::min(dark_low,pixel); dark_high = std::max(dark_high,pixel);
            } else {
                light_low = std::min(light_low,pixel); light_high = std::max(light_high,pixel);
            }
        }
    if (static_cast<int>(dark_high)-dark_low >= 7 ||
        static_cast<int>(light_high)-light_low >= 7 ||
        static_cast<int>(light_low)-dark_high < 12) return false;
    const int dark = (dark_low+dark_high)/2, light = (light_low+light_high)/2;
    for (int y = top; y < bottom; ++y) {
        const auto* row = gray+static_cast<std::size_t>(y)*stride;
        const int module_y = std::clamp(static_cast<int>((y-candidate.y)/pitch_y),0,candidate.side-1);
        for (int x = left; x < right; ++x) {
            const int module_x = std::clamp(static_cast<int>((x-candidate.x)/pitch_x),0,candidate.side-1);
            const int expected = candidate.modules[static_cast<std::size_t>(module_y)*candidate.side+module_x]
                ? dark : light;
            if (std::abs(static_cast<int>(row[x])-expected) >= 7) return false;
        }
    }
    std::vector<std::uint8_t> residual(static_cast<std::size_t>(width)*height);
    for (int y = 0; y < height; ++y)
        std::copy_n(gray+static_cast<std::size_t>(y)*stride,width,
                    residual.data()+static_cast<std::size_t>(y)*width);
    for (int y = top; y < bottom; ++y)
        std::fill(residual.begin()+static_cast<std::size_t>(y)*width+left,
                  residual.begin()+static_cast<std::size_t>(y)*width+right,ring_high);
    if (may_linear(residual.data(),width,height,width)) return false;
    if (has_possible_qr_row_edges(residual.data(),width,height,width)) return false;
    return true;
}

inline bool quick_qrs_cover_all_edges(const std::uint8_t* gray, int width, int height,
                                      int stride, const std::vector<QrCandidate>& candidates) {
    return qr_coverage_impl::multiple(gray,width,height,stride,candidates);
}

inline std::vector<QrCandidate> quick_qr_candidates(const std::uint8_t* gray, int width,
                                                     int height, int stride, unsigned max_candidates) {
    std::vector<QrCandidate> out;
    if (max_candidates == 0) return out;
    QrCandidate candidate;
    if (qr_detect_impl::quick_square(gray,width,height,stride,candidate))
        out.push_back(std::move(candidate));
    return out;
}

inline std::vector<QrCandidate> find_qr_candidates(const std::uint8_t* gray, int width, int height,
                                                    int stride, unsigned max_candidates) {
    if (!gray || width < 21 || height < 21 || width > 8192 || height > 8192 ||
        static_cast<std::uint64_t>(width) * height > 64u * 1024u * 1024u ||
        stride < width || max_candidates == 0) return {};
    int contrast = 0;
    const int threshold = qr_detect_impl::global_threshold(gray,width,height,stride,contrast);
    if (contrast < 12) return {};
    // Su scene con range globale ristretto, un gradiente rumoroso puo'
    // simulare bordi binari: chiediamo prima un salto reale di luminanza.
    if (contrast < 48 && !qr_detect_impl::has_high_contrast_edges(gray,width,height,stride))
        return {};
    const auto global = qr_detect_impl::binarize(gray,width,height,stride,false,threshold);
    auto out = qr_detect_impl::candidates_from_image(global,max_candidates);
    if (out.empty() && !qr_detect_impl::has_two_dimensional_edges(gray,width,height,stride,global))
        return {};
    // Un frame puo' contenere codici in zone con esposizioni incompatibili
    // per una sola soglia globale. In quel caso si uniscono i candidati
    // dell'adattiva, mantenendo la via rapida per scene uniformi.
    qr_detect_impl::PixelRect uncovered_region;
    const bool uncovered = !out.empty() &&
        qr_detect_impl::has_uncovered_two_dimensional_edges(gray,width,height,stride,out,&uncovered_region);
    const bool uneven = !out.empty() && qr_detect_impl::exposure_span(gray,width,height,stride) > 40;
    if (out.empty() || uneven || uncovered) {
        const bool cropped = uncovered && uncovered_region.w >= 42 && uncovered_region.h >= 42 &&
            static_cast<std::uint64_t>(uncovered_region.w) * uncovered_region.h * 4 <
            static_cast<std::uint64_t>(width) * height * 3;
        const int crop_x = cropped ? uncovered_region.x : 0;
        const int crop_y = cropped ? uncovered_region.y : 0;
        const int crop_w = cropped ? uncovered_region.w : width;
        const int crop_h = cropped ? uncovered_region.h : height;
        const auto adaptive = qr_detect_impl::binarize(
            gray + static_cast<std::size_t>(crop_y)*stride+crop_x,
            crop_w,crop_h,stride,true,threshold);
        auto more = qr_detect_impl::candidates_from_image(adaptive,max_candidates);
        for (auto& candidate : more) {
            if (out.size() >= max_candidates) break;
            candidate.x += crop_x;
            candidate.y += crop_y;
            bool identical = false;
            for (const auto& existing : out)
                if (existing.side == candidate.side && existing.modules == candidate.modules &&
                    qr_detect_impl::box_iou(existing,candidate) > 0.88) {
                    identical = true; break;
                }
            if (!identical) out.push_back(std::move(candidate));
        }
    }
    return out;
}

// Ultima corsia per QR reali deformati: una correzione bilineare del quarto
// angolo, provata soltanto quando il decoder RS con geometria affine fallisce.
// Il callback del chiamante convalida ogni proposta; nessun contenuto viene
// accettato sulla sola forma dei finder.
template <typename Validate>
inline std::vector<QrCandidate> find_bilinear_qr_candidates_validated(const std::uint8_t* gray,
                                                                       int width, int height,
                                                                       int stride,
                                                                       unsigned max_candidates,
                                                                       Validate&& validate) {
    std::vector<QrCandidate> out;
    if (!gray || width < 21 || height < 21 || stride < width || max_candidates == 0)
        return out;
    int contrast = 0;
    const int threshold = qr_detect_impl::global_threshold(gray,width,height,stride,contrast);
    if (contrast < 12) return out;
    unsigned trials = 0, validations = 0;
    for (bool adaptive : {false,true}) {
        const auto image = qr_detect_impl::binarize(gray,width,height,stride,adaptive,threshold);
        const auto finders = qr_detect_impl::find_finders(image);
        const std::size_t n = std::min<std::size_t>(finders.size(),10);
        for (std::size_t a = 0; a < n && out.size() < max_candidates; ++a)
            for (std::size_t b = 0; b < n && out.size() < max_candidates; ++b)
                for (std::size_t c = b+1; c < n && out.size() < max_candidates; ++c) {
                    if (a == b || a == c) continue;
                    const auto& tl = finders[a];
                    const auto *tr = &finders[b], *bl = &finders[c];
                    double dx1=tr->x-tl.x,dy1=tr->y-tl.y;
                    double dx2=bl->x-tl.x,dy2=bl->y-tl.y;
                    const double d1=std::hypot(dx1,dy1),d2=std::hypot(dx2,dy2);
                    if (d1<10 || d2<10 || d1/d2<0.5 || d1/d2>2.0) continue;
                    const double dot=(dx1*dx2+dy1*dy2)/(d1*d2);
                    if (std::abs(dot)>0.5) continue;
                    if (dx1*dy2-dy1*dx2<0) {
                        std::swap(tr,bl); std::swap(dx1,dx2); std::swap(dy1,dy2);
                    }
                    const double pitch=(tl.module+tr->module+bl->module)/3.0;
                    if (pitch<1.3) continue;
                    const double estimated=(d1+d2)/(2*pitch)+7.0;
                    const int base=std::clamp(static_cast<int>(std::round((estimated-21)/4))+1,1,40);
                    for (int delta : {0,-1,1}) {
                        const int version=base+delta;
                        if (version<1 || version>40) continue;
                        const int side=17+4*version;
                        if (std::abs(side-estimated)>std::max(8.0,estimated*0.25)) continue;
                        for (int ring=0;ring<=10;ring+=2)
                            for (int sx=-ring;sx<=ring;sx+=2)
                                for (int sy=-ring;sy<=ring;sy+=2) {
                                    if (std::max(std::abs(sx),std::abs(sy))!=ring) continue;
                                    if (++trials>5000 || validations>128) return out;
                                    QrCandidate candidate;
                                    if (!qr_detect_impl::sample_bilinear(image,tl,*tr,*bl,side,
                                                                          sx,sy,0,candidate)) continue;
                                    if (++validations>128) return out;
                                    if (!validate(candidate)) continue;
                                    bool duplicate=false;
                                    for (const auto& existing:out)
                                        if (existing.side==candidate.side &&
                                            qr_detect_impl::box_iou(existing,candidate)>0.80) {
                                            duplicate=true;break;
                                        }
                                    if (!duplicate) out.push_back(std::move(candidate));
                                    if (out.size()>=max_candidates) return out;
                                }
                    }
                }
    }
    return out;
}

template <typename Validate>
inline std::vector<QrCandidate> find_projective_qr_candidates_validated(const std::uint8_t* gray,
                                                                         int width, int height,
                                                                         int stride,
                                                                         unsigned max_candidates,
                                                                         Validate&& validate, bool fast_single=false) {
    std::vector<QrCandidate> out;
    if (!gray || width < 21 || height < 21 || width > 256 || height > 256 ||
        stride < width || max_candidates == 0) return out;
    int contrast=0;
    const int threshold=qr_detect_impl::global_threshold(gray,width,height,stride,contrast);
    if (contrast<12) return out;
    constexpr double offsets[] = {0,-0.5,0.5,-1,1,-1.5,1.5,-2,2};
    const auto global_image=qr_detect_impl::binarize(gray,width,height,stride,false,threshold);
    const auto adaptive_image=qr_detect_impl::binarize(gray,width,height,stride,true,threshold);
    const auto low_image=qr_detect_impl::binarize(gray,width,height,stride,false,
                                                 std::max(16,threshold*47/100));
    std::vector<qr_detect_impl::Finder> finders;
    const auto append_finders=[&](const qr_detect_impl::BinaryImage& image) {
        for (const auto& candidate:qr_detect_impl::find_finders(image)) {
            bool duplicate=false;
            for (const auto& existing:finders)
                if (std::hypot(existing.x-candidate.x,existing.y-candidate.y) <
                    std::max(2.0,std::min(existing.module,candidate.module)*0.65)) {
                    duplicate=true;break;
                }
            if (!duplicate) finders.push_back(candidate);
        }
    };
    append_finders(global_image);
    append_finders(adaptive_image);
    append_finders(low_image);
    std::sort(finders.begin(),finders.end(),[](const auto& a,const auto& b){return a.hits>b.hits;});
    const std::size_t n=std::min<std::size_t>(finders.size(),12);
    struct Triple {std::size_t a,b,c;double score;};
    std::vector<Triple> triples;
    for (std::size_t ia=0;ia<n;++ia)for(std::size_t ib=0;ib<n;++ib)
        for(std::size_t ic=ib+1;ic<n;++ic) {
            if (ia==ib || ia==ic) continue;
            const auto& tl=finders[ia];
            const auto& tr=finders[ib];
            const auto& bl=finders[ic];
            const double dx1=tr.x-tl.x,dy1=tr.y-tl.y;
            const double dx2=bl.x-tl.x,dy2=bl.y-tl.y;
            const double d1=std::hypot(dx1,dy1),d2=std::hypot(dx2,dy2);
            if (d1<10 || d2<10 || d1/d2<0.45 || d1/d2>2.2) continue;
            const double dot=std::abs((dx1*dx2+dy1*dy2)/(d1*d2));
            if (dot>0.60) continue;
            const double score=3.0*(tl.hits+tr.hits+bl.hits)-20.0*dot-
                               5.0*std::abs(std::log(d1/d2));
            triples.push_back({ia,ib,ic,score});
        }
    std::sort(triples.begin(),triples.end(),[](const Triple& a,const Triple& b) {
        return a.score>b.score;
    });
    // A small prediction budget runs before the unchanged exhaustive search.
    // On failure the original ordering and its original validation budget run.
    if (fast_single && !triples.empty()) {
        const auto& image=adaptive_image;
        const auto& triple=triples.front();
        auto tl=finders[triple.a],tr=finders[triple.b],bl=finders[triple.c];
        double dx1=tr.x-tl.x,dy1=tr.y-tl.y;
        double dx2=bl.x-tl.x,dy2=bl.y-tl.y;
        const double d1=std::hypot(dx1,dy1),d2=std::hypot(dx2,dy2);
        if(dx1*dy2-dy1*dx2<0) {std::swap(tr,bl);std::swap(dx1,dx2);std::swap(dy1,dy2);}
        const double pitch=(tl.module+tr.module+bl.module)/3.0;
        if(pitch>=1.3) {
            const double estimated=(d1+d2)/(2*pitch)+7.0;
            const double version_guess=std::round((estimated-21)/4);
            const int version=std::isfinite(version_guess)
                ? std::clamp(static_cast<int>(std::clamp(version_guess,-100.0,100.0))+1,1,40)
                : 0;
            const int side=17+4*version;
            if(version>=1 && std::abs(side-estimated)<=std::max(9.0,estimated*0.30)) {
                const double top_pitch=(tl.module+tr.module)/2;
                const double bend_guess=top_pitch>0
                    ? std::round((tr.x-tl.x)*(bl.module/top_pitch-1)/2) : 0;
                const int predicted_bend=std::isfinite(bend_guess)
                    ? static_cast<int>(std::clamp(bend_guess,-100.0,100.0))*2 : 0;
                const std::array<std::array<int,2>,8> bends={{{0,0},{0,-14},
                    {predicted_bend-6,0},{predicted_bend-6,-14},
                    {predicted_bend,0},{predicted_bend,-14},
                    {predicted_bend+6,0},{predicted_bend+6,-14}}};
                const auto attempt=[&](double ox,double oy,int bx,int by) {
                    if(bx<-36 || bx>36)return false;
                    auto a=tl,b=tr,c=bl;
                    a.x+=ox;b.x+=ox;c.x+=ox;
                    a.y+=oy;b.y+=oy;c.y+=oy;
                    QrCandidate candidate;
                    if(!qr_detect_impl::sample_projective(image,a,b,c,side,bx,by,true,candidate) ||
                       !validate(candidate))return false;
                    out.push_back(std::move(candidate));
                    return true;
                };
                for(const auto& bend:bends)
                    if(attempt(0,0,bend[0],bend[1]))return out;
                if(triple.score>=100.0) {
                    struct Trial {double ox,oy,r2;int bx,by;unsigned order,score;};
                    std::vector<Trial> trials;
                    trials.reserve(640);
                    constexpr double offsets[]={0,-0.5,0.5,-1,1,-1.5,1.5,-2,2};
                    for(double oy:offsets)for(double ox:offsets) {
                        if(ox==0 && oy==0)continue;
                        auto a=tl,b=tr,c=bl;
                        a.x+=ox;b.x+=ox;c.x+=ox;
                        a.y+=oy;b.y+=oy;c.y+=oy;
                        for(const auto& bend:bends) {
                            if(bend[0]<-36 || bend[0]>36)continue;
                            const unsigned score=qr_detect_impl::projective_format_score(
                                image,a,b,c,side,bend[0],bend[1]);
                            trials.push_back({ox,oy,ox*ox+oy*oy,bend[0],bend[1],
                                              static_cast<unsigned>(trials.size()),score});
                        }
                    }
                    std::sort(trials.begin(),trials.end(),[](const auto& a,const auto& b) {
                        if(a.score!=b.score)return a.score<b.score;
                        if(a.r2!=b.r2)return a.r2<b.r2;
                        return a.order<b.order;
                    });
                    const std::size_t budget=std::min<std::size_t>(64,trials.size());
                    for(std::size_t i=0;i<budget;++i) {
                        const auto& trial=trials[i];
                        if(attempt(trial.ox,trial.oy,trial.bx,trial.by))return out;
                    }
                }
            }
        }
    }
    for (const auto* image_ptr:{&adaptive_image,&global_image}) {
        const auto& image=*image_ptr;
        unsigned validations=0;
        for (const auto& triple:triples) {
                auto tl=finders[triple.a],tr=finders[triple.b],bl=finders[triple.c];
                double dx1=tr.x-tl.x,dy1=tr.y-tl.y;
                double dx2=bl.x-tl.x,dy2=bl.y-tl.y;
                const double d1=std::hypot(dx1,dy1),d2=std::hypot(dx2,dy2);
                if (dx1*dy2-dy1*dx2<0) {std::swap(tr,bl);std::swap(dx1,dx2);std::swap(dy1,dy2);}
                bool already=false;
                for (const auto& existing:out)
                    if (tl.x>=existing.x && tl.x<=existing.x+existing.w &&
                        tl.y>=existing.y && tl.y<=existing.y+existing.h) {already=true;break;}
                if (already) continue;
                const double pitch=(tl.module+tr.module+bl.module)/3.0;
                if (pitch<1.3) continue;
                const double estimated=(d1+d2)/(2*pitch)+7.0;
                const int base=std::clamp(static_cast<int>(std::round((estimated-21)/4))+1,1,40);
                const double top_pitch=(tl.module+tr.module)/2;
                const int predicted_bend=top_pitch>0
                    ? static_cast<int>(std::round((tr.x-tl.x)*(bl.module/top_pitch-1)/2))*2 : 0;
                const std::array<std::array<int,2>,8> bends = {{{0,0},{0,-14},
                    {predicted_bend-6,0},{predicted_bend-6,-14},
                    {predicted_bend,0},{predicted_bend,-14},
                    {predicted_bend+6,0},{predicted_bend+6,-14}}};
                for (int delta:{0,-1,1}) {
                    const int version=base+delta;
                    if (version<1 || version>40) continue;
                    const int side=17+4*version;
                    if (std::abs(side-estimated)>std::max(9.0,estimated*0.30)) continue;
                    bool found=false;
                    for (double oy:offsets) { if(found)break;
                        for(double ox:offsets) { if(found)break;
                            auto shifted_tl=tl,shifted_tr=tr,shifted_bl=bl;
                            shifted_tl.x+=ox;shifted_tr.x+=ox;shifted_bl.x+=ox;
                            shifted_tl.y+=oy;shifted_tr.y+=oy;shifted_bl.y+=oy;
                            for(const auto& bend:bends) { if(found)break;
                                    const int bend_x=bend[0],bend_y=bend[1];
                                    if (bend_x<-36 || bend_x>36) continue;
                                    QrCandidate candidate;
                                    if (!qr_detect_impl::sample_projective(image,shifted_tl,shifted_tr,
                                            shifted_bl,side,bend_x,bend_y,true,candidate)) continue;
                                    if (++validations>1000) break;
                                    if (!validate(candidate)) continue;
                                    bool duplicate=false;
                                    for (const auto& existing:out)
                                        if (existing.side==candidate.side &&
                                            qr_detect_impl::box_iou(existing,candidate)>0.80) {
                                            duplicate=true;break;
                                        }
                                    if (!duplicate) out.push_back(std::move(candidate));
                                    found=true;break;
                            }
                        }
                    }
                    if(found)break;
                }
                if(out.size()>=max_candidates)return out;
            }
    }
    return out;
}

// Predizione vettoriale su matrice di tile XOR: propone ROI 2D e valida ogni
// matrice tramite il decoder del chiamante. Se una proposta non e' affidabile
// ricade sul percorso completo, senza confermare dati da un solo finder.
template <typename Validate>
inline std::vector<QrCandidate> find_qr_candidates_validated(const std::uint8_t* gray,
                                                              int width, int height, int stride,
                                                              unsigned max_candidates,
                                                              Validate&& validate, bool fast_single=false) {
    if (!gray || width < 21 || height < 21 || stride < width || max_candidates == 0)
        return {};
    std::vector<QrCandidate> out;
    out.reserve(std::min(4u,max_candidates));
    const auto full_fallback = [&]() {
        // Il certificato riguarda soltanto i finder globali/adattivi: le
        // proposte quick_square sulle tile devono essere gia' state provate.
        if (out.empty() && (width > 256 || height > 256)) {
            int contrast = 0;
            const int threshold = qr_detect_impl::global_threshold(gray,width,height,stride,contrast);
            if (contrast >= 12 &&
                (qr_finder_rows_impossible(gray,width,height,stride,threshold) ||
                 qr_linear_negative_impl::negative_before_full(
                     gray,width,height,stride,threshold)))
                return out;
        }
        auto full = find_qr_candidates(gray,width,height,stride,max_candidates);
        for (auto& candidate : full) {
            if (out.size() >= max_candidates) break;
            if (!validate(candidate)) continue;
            bool duplicate = false;
            for (const auto& existing : out)
                if (existing.side == candidate.side &&
                    qr_detect_impl::box_iou(existing,candidate) > 0.88) {
                    duplicate = true; break;
                }
            if (!duplicate) out.push_back(std::move(candidate));
        }
        bool projective_tried=false;
        if(fast_single && out.empty() && full.size()<=2 &&
           width<=256 && height<=256 &&
           quick_finder_ratio_hint(gray,width,height,stride)) {
            projective_tried=true;
            auto warped=find_projective_qr_candidates_validated(
                gray,width,height,stride,max_candidates,validate,true);
            for(auto& candidate:warped) {
                if(out.size()>=max_candidates)break;
                out.push_back(std::move(candidate));
            }
        }
        if (out.empty() && !full.empty() && width <= 512 && height <= 512) {
            auto warped = find_bilinear_qr_candidates_validated(
                gray,width,height,stride,max_candidates,validate);
            for (auto& candidate : warped) {
                if (out.size() >= max_candidates) break;
                out.push_back(std::move(candidate));
            }
        }
        if (out.empty() && !projective_tried && width <= 256 && height <= 256 &&
            quick_finder_ratio_hint(gray,width,height,stride)) {
            auto warped = find_projective_qr_candidates_validated(
                gray,width,height,stride,max_candidates,validate,fast_single);
            for (auto& candidate : warped) {
                if (out.size() >= max_candidates) break;
                out.push_back(std::move(candidate));
            }
        }
        return out;
    };
    if (quick_qr_hint(gray,width,height,stride)) {
        auto quick = quick_qr_candidates(gray,width,height,stride,1);
        if (!quick.empty() && validate(quick.front()))
            out.push_back(std::move(quick.front()));
    }
    if (!has_possible_qr_row_edges(gray,width,height,stride)) {
        if (out.empty() || quick_qrs_cover_all_edges(gray,width,height,stride,out))
            return out;
    }
    for (unsigned attempt = 0; attempt < max_candidates; ++attempt) {
        qr_detect_impl::PixelRect area;
        if (!qr_detect_impl::has_uncovered_two_dimensional_edges(
                gray,width,height,stride,out,&area)) {
            if (!out.empty() && quick_qrs_cover_all_edges(gray,width,height,stride,out))
                return out;
            return full_fallback();
        }
        if (area.w < 42 || area.h < 42 ||
            static_cast<std::uint64_t>(area.w)*area.h*4 >=
                static_cast<std::uint64_t>(width)*height*3)
            break;
        QrCandidate candidate;
        const auto* crop = gray+static_cast<std::size_t>(area.y)*stride+area.x;
        if (!qr_detect_impl::quick_square(crop,area.w,area.h,stride,candidate)) break;
        candidate.x += area.x;
        candidate.y += area.y;
        if (!validate(candidate)) break;
        bool duplicate = false;
        for (const auto& existing : out)
            if (qr_detect_impl::box_iou(existing,candidate) > 0.88) {
                duplicate = true; break;
            }
        if (duplicate) break;
        out.push_back(std::move(candidate));
        if (out.size() >= max_candidates) return out;
    }
    return full_fallback();
}

} // namespace miraOCR::detail
