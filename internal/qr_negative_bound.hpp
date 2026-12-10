#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#if (defined(__SSE2__) || defined(_M_X64)) && !defined(MIRAOCR_QR_NEGATIVE_SCALAR)
#include <emmintrin.h>
#endif
#if defined(_MSC_VER)
#include <intrin.h>
#endif

namespace miraOCR::detail {

// Certificato negativo, non predittore: trova un limite superiore al numero di
// transizioni che il finder puo' vedere in ciascuna scanline. Un valore true
// prova assenza di finder per le binarizzazioni globale e adattiva.
// Il fallback proiettivo usa anche una terza soglia: per quel perimetro il
// certificato non si applica e restituisce sempre false.
inline bool qr_finder_rows_impossible(const std::uint8_t* gray, int width, int height,
                                      int stride, int global) {
    if (!gray || width < 3 || height < 1 || stride < width || global < 0 ||
        global > 255 || (width <= 256 && height <= 256)) return false;

    std::uint8_t maximum = 0;
#if (defined(__SSE2__) || defined(_M_X64)) && !defined(MIRAOCR_QR_NEGATIVE_SCALAR)
    __m128i vector_max = _mm_setzero_si128();
#endif
    for (int y = 0; y < height; ++y) {
        const auto* row = gray + static_cast<std::size_t>(y) * stride;
        int x = 0;
#if (defined(__SSE2__) || defined(_M_X64)) && !defined(MIRAOCR_QR_NEGATIVE_SCALAR)
        for (; x + 16 <= width; x += 16)
            vector_max = _mm_max_epu8(vector_max,
                _mm_loadu_si128(reinterpret_cast<const __m128i*>(row+x)));
#endif
        for (; x < width; ++x) maximum = std::max(maximum,row[x]);
    }
#if (defined(__SSE2__) || defined(_M_X64)) && !defined(MIRAOCR_QR_NEGATIVE_SCALAR)
    alignas(16) std::uint8_t lanes[16];
    _mm_store_si128(reinterpret_cast<__m128i*>(lanes),vector_max);
    for (std::uint8_t value : lanes) maximum = std::max(maximum,value);
#endif

    const double floor_threshold = global * 0.53;
    // Nero forzato: v < floor. Bianco forzato: v+3 >= massimo esatto, quindi
    // (v+3)*area >= somma di qualunque box locale e v >= floor.
    const auto forced = [&](std::uint8_t value) {
        if (value < floor_threshold) return 1;
        if (static_cast<int>(value)+3 >= maximum) return 0;
        return -1;
    };
    const int row_step = std::max(1,height/500);
    for (int y = 0; y < height; y += row_step) {
        const auto* row = gray + static_cast<std::size_t>(y) * stride;
        unsigned global_edges = 0, adaptive_bound = 0;
        const auto count_edge = [&](int x) {
            global_edges += (row[x] < global) != (row[x-1] < global);
            const int a = forced(row[x]), b = forced(row[x-1]);
            adaptive_bound += a < 0 || b < 0 || a != b;
        };
        if (width > 1 && std::abs(static_cast<int>(row[1])-row[0]) >= 8)
            count_edge(1);
        int x = 2;
#if (defined(__SSE2__) || defined(_M_X64)) && !defined(MIRAOCR_QR_NEGATIVE_SCALAR)
        const __m128i sign = _mm_set1_epi8(static_cast<char>(0x80));
        const __m128i limit = _mm_set1_epi8(static_cast<char>(7 ^ 0x80));
        for (; x + 16 <= width && global_edges < 8 && adaptive_bound < 8; x += 16) {
            const auto curr = _mm_loadu_si128(reinterpret_cast<const __m128i*>(row+x));
            const auto prev1 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(row+x-1));
            const auto prev2 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(row+x-2));
            const auto diff1 = _mm_max_epu8(_mm_subs_epu8(curr,prev1),
                                             _mm_subs_epu8(prev1,curr));
            const auto diff2 = _mm_max_epu8(_mm_subs_epu8(curr,prev2),
                                             _mm_subs_epu8(prev2,curr));
            const auto diff = _mm_max_epu8(diff1,diff2);
            unsigned mask = static_cast<unsigned>(_mm_movemask_epi8(
                _mm_cmpgt_epi8(_mm_xor_si128(diff,sign),limit)));
            while (mask) {
                unsigned long bit = 0;
#if defined(_MSC_VER)
                _BitScanForward(&bit,mask);
#else
                bit = static_cast<unsigned long>(__builtin_ctz(mask));
#endif
                mask &= mask-1;
                count_edge(x+static_cast<int>(bit));
                if (global_edges >= 8 || adaptive_bound >= 8) break;
            }
        }
#endif
        for (; x < width && global_edges < 8 && adaptive_bound < 8; ++x)
            if (std::abs(static_cast<int>(row[x])-row[x-1]) >= 8 ||
                std::abs(static_cast<int>(row[x])-row[x-2]) >= 8)
                count_edge(x);
        if (global_edges >= 8 || adaptive_bound >= 8) return false;
    }
    return true;
}

} // namespace miraOCR::detail
