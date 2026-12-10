#pragma once

// Da includere dopo miraOCR.hpp. Predizione di ROI per un flusso video AR:
// ogni ROI deve essere comunque decodificata dal chiamante. Nessuna cache di
// risultati e nessuna assunzione che due frame identici siano lo stesso scan.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#if !defined(MIRAOCR_PREDICT_FORCE_SCALAR) && \
    (defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2))
#define MIRAOCR_PREDICT_SSE2 1
#include <emmintrin.h>
#else
#define MIRAOCR_PREDICT_SSE2 0
#endif

namespace miraOCR::detail {

// Early-out conservativo per Gray8: cerca un salto di luminanza >= delta tra
// pixel vicini (distanza 1, 2 o 4) sia in x sia in y. Il test esamina TUTTI i
// pixel; non e' una sottocampionatura della foto. Il confronto a distanza 4
// include transizioni sfumate che non superano delta in un singolo pixel.
// La decisione finale del fallback e' del caller.
inline bool has_strong_edges_gray8(const std::uint8_t* gray, int width, int height,
                                   int stride, std::uint8_t delta = 8) noexcept {
    if (!gray || width <= 0 || height <= 0 || stride < width || delta == 0) return false;
#if MIRAOCR_PREDICT_SSE2
    const __m128i subtract = _mm_set1_epi8(static_cast<char>(delta - 1));
    const __m128i zero = _mm_setzero_si128();
    for (int y = 0; y < height; ++y) {
        const auto* row = gray + static_cast<std::size_t>(y) * stride;
        const auto* above = y ? row - stride : nullptr;
        int x = 4;
        for (; x + 15 < width; x += 16) {
            const __m128i pixels = _mm_loadu_si128(reinterpret_cast<const __m128i*>(row + x));
            const __m128i left = _mm_loadu_si128(reinterpret_cast<const __m128i*>(row + x - 1));
            const __m128i left2 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(row + x - 2));
            const __m128i left4 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(row + x - 4));
            __m128i diff = _mm_or_si128(_mm_or_si128(_mm_subs_epu8(pixels,left),
                                                  _mm_subs_epu8(left,pixels)),
                                        _mm_or_si128(_mm_or_si128(_mm_subs_epu8(pixels,left2),
                                                                  _mm_subs_epu8(left2,pixels)),
                                                     _mm_or_si128(_mm_subs_epu8(pixels,left4),
                                                                  _mm_subs_epu8(left4,pixels))));
            if (above) {
                const __m128i up = _mm_loadu_si128(reinterpret_cast<const __m128i*>(above + x));
                diff = _mm_or_si128(diff, _mm_or_si128(_mm_subs_epu8(pixels,up),
                                                     _mm_subs_epu8(up,pixels)));
            }
            if (y >= 2) {
                const __m128i up2 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(row - static_cast<std::size_t>(2)*stride + x));
                diff = _mm_or_si128(diff, _mm_or_si128(_mm_subs_epu8(pixels,up2),
                                                     _mm_subs_epu8(up2,pixels)));
            }
            if (y >= 4) {
                const __m128i up4 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(row - static_cast<std::size_t>(4)*stride + x));
                diff = _mm_or_si128(diff, _mm_or_si128(_mm_subs_epu8(pixels,up4),
                                                     _mm_subs_epu8(up4,pixels)));
            }
            const __m128i positive = _mm_subs_epu8(diff, subtract);
            if (_mm_movemask_epi8(_mm_cmpeq_epi8(positive,zero)) != 0xffff) return true;
        }
        for (; x < width; ++x) {
            if ((x && std::abs(static_cast<int>(row[x]) - row[x-1]) >= delta) ||
                (x >= 2 && std::abs(static_cast<int>(row[x]) - row[x-2]) >= delta) ||
                (x >= 4 && std::abs(static_cast<int>(row[x]) - row[x-4]) >= delta) ||
                (above && std::abs(static_cast<int>(row[x]) - above[x]) >= delta) ||
                (y >= 2 && std::abs(static_cast<int>(row[x]) - (row-static_cast<std::size_t>(2)*stride)[x]) >= delta) ||
                (y >= 4 && std::abs(static_cast<int>(row[x]) - (row-static_cast<std::size_t>(4)*stride)[x]) >= delta)) return true;
        }
        // Le prime quattro colonne non erano nel vettore orizzontale.
        for (int first = 0; first < std::min(width,4); ++first)
            if ((first && std::abs(static_cast<int>(row[first]) - row[first-1]) >= delta) ||
                (first >= 2 && std::abs(static_cast<int>(row[first]) - row[first-2]) >= delta) ||
                (above && std::abs(static_cast<int>(row[first]) - above[first]) >= delta) ||
                (y >= 2 && std::abs(static_cast<int>(row[first]) - (row-static_cast<std::size_t>(2)*stride)[first]) >= delta) ||
                (y >= 4 && std::abs(static_cast<int>(row[first]) - (row-static_cast<std::size_t>(4)*stride)[first]) >= delta)) return true;
    }
#else
    for (int y = 0; y < height; ++y) {
        const auto* row = gray + static_cast<std::size_t>(y) * stride;
        const auto* above = y ? row - stride : nullptr;
        for (int x = 0; x < width; ++x) {
            if ((x && std::abs(static_cast<int>(row[x]) - row[x-1]) >= delta) ||
                (x >= 2 && std::abs(static_cast<int>(row[x]) - row[x-2]) >= delta) ||
                (x >= 4 && std::abs(static_cast<int>(row[x]) - row[x-4]) >= delta) ||
                (above && std::abs(static_cast<int>(row[x]) - above[x]) >= delta) ||
                (y >= 2 && std::abs(static_cast<int>(row[x]) - (row-static_cast<std::size_t>(2)*stride)[x]) >= delta) ||
                (y >= 4 && std::abs(static_cast<int>(row[x]) - (row-static_cast<std::size_t>(4)*stride)[x]) >= delta)) return true;
        }
    }
#endif
    return false;
}

struct Gray8EdgeSummary {
    std::uint8_t minimum = 255;
    std::uint8_t maximum = 0;
    bool has_strong_edge = false;
    bool valid = false;
    bool complete = false; // min/max coprono l'intero frame solo se true

    int span() const { return valid && complete ? static_cast<int>(maximum) - minimum : 0; }
};

// Min/max GLOBALI esatti e bordi nello stesso passaggio, compresi i pixel di
// bordo e quelli in righe con stride. Non termina al primo bordo perche' i
// valori minimum/maximum devono descrivere tutto il frame.
inline Gray8EdgeSummary summarize_gray8_edges(const std::uint8_t* gray, int width,
                                               int height, int stride,
                                               std::uint8_t delta = 8) noexcept {
    Gray8EdgeSummary summary;
    if (!gray || width <= 0 || height <= 0 || stride < width || delta == 0) return summary;
    summary.valid = true;
#if MIRAOCR_PREDICT_SSE2
    __m128i min_vector = _mm_set1_epi8(static_cast<char>(0xff));
    __m128i max_vector = _mm_setzero_si128();
    const __m128i subtract = _mm_set1_epi8(static_cast<char>(delta - 1));
    const __m128i zero = _mm_setzero_si128();
    for (int y = 0; y < height; ++y) {
        const auto* row = gray + static_cast<std::size_t>(y) * stride;
        const auto* above = y ? row - stride : nullptr;
        int x = 4;
        for (; x + 15 < width; x += 16) {
            const __m128i pixels = _mm_loadu_si128(reinterpret_cast<const __m128i*>(row+x));
            min_vector = _mm_min_epu8(min_vector,pixels);
            max_vector = _mm_max_epu8(max_vector,pixels);
            const __m128i left = _mm_loadu_si128(reinterpret_cast<const __m128i*>(row+x-1));
            const __m128i left2 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(row+x-2));
            const __m128i left4 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(row+x-4));
            __m128i difference = _mm_or_si128(_mm_or_si128(_mm_subs_epu8(pixels,left),
                                                        _mm_subs_epu8(left,pixels)),
                                               _mm_or_si128(_mm_or_si128(_mm_subs_epu8(pixels,left2),
                                                                         _mm_subs_epu8(left2,pixels)),
                                                            _mm_or_si128(_mm_subs_epu8(pixels,left4),
                                                                         _mm_subs_epu8(left4,pixels))));
            if (above) {
                const __m128i up = _mm_loadu_si128(reinterpret_cast<const __m128i*>(above+x));
                difference = _mm_or_si128(difference,
                    _mm_or_si128(_mm_subs_epu8(pixels,up),_mm_subs_epu8(up,pixels)));
            }
            if (y >= 2) {
                const __m128i up2 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(row-static_cast<std::size_t>(2)*stride+x));
                difference = _mm_or_si128(difference,
                    _mm_or_si128(_mm_subs_epu8(pixels,up2),_mm_subs_epu8(up2,pixels)));
            }
            if (y >= 4) {
                const __m128i up4 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(row-static_cast<std::size_t>(4)*stride+x));
                difference = _mm_or_si128(difference,
                    _mm_or_si128(_mm_subs_epu8(pixels,up4),_mm_subs_epu8(up4,pixels)));
            }
            const __m128i positive = _mm_subs_epu8(difference,subtract);
            summary.has_strong_edge |=
                _mm_movemask_epi8(_mm_cmpeq_epi8(positive,zero)) != 0xffff;
        }
        for (; x < width; ++x) {
            summary.minimum = std::min(summary.minimum,row[x]);
            summary.maximum = std::max(summary.maximum,row[x]);
            summary.has_strong_edge |=
                (x && std::abs(static_cast<int>(row[x])-row[x-1]) >= delta) ||
                (x >= 2 && std::abs(static_cast<int>(row[x])-row[x-2]) >= delta) ||
                (x >= 4 && std::abs(static_cast<int>(row[x])-row[x-4]) >= delta) ||
                (above && std::abs(static_cast<int>(row[x])-above[x]) >= delta) ||
                (y >= 2 && std::abs(static_cast<int>(row[x])-(row-static_cast<std::size_t>(2)*stride)[x]) >= delta) ||
                (y >= 4 && std::abs(static_cast<int>(row[x])-(row-static_cast<std::size_t>(4)*stride)[x]) >= delta);
        }
        for (int first = 0; first < std::min(width,4); ++first) {
            summary.minimum = std::min(summary.minimum,row[first]);
            summary.maximum = std::max(summary.maximum,row[first]);
            summary.has_strong_edge |=
                (first && std::abs(static_cast<int>(row[first])-row[first-1]) >= delta) ||
                (first >= 2 && std::abs(static_cast<int>(row[first])-row[first-2]) >= delta) ||
                (above && std::abs(static_cast<int>(row[first])-above[first]) >= delta) ||
                (y >= 2 && std::abs(static_cast<int>(row[first])-(row-static_cast<std::size_t>(2)*stride)[first]) >= delta) ||
                (y >= 4 && std::abs(static_cast<int>(row[first])-(row-static_cast<std::size_t>(4)*stride)[first]) >= delta);
        }
    }
    alignas(16) std::uint8_t min_bytes[16], max_bytes[16];
    _mm_store_si128(reinterpret_cast<__m128i*>(min_bytes),min_vector);
    _mm_store_si128(reinterpret_cast<__m128i*>(max_bytes),max_vector);
    for (int i = 0; i < 16; ++i) {
        summary.minimum = std::min(summary.minimum,min_bytes[i]);
        summary.maximum = std::max(summary.maximum,max_bytes[i]);
    }
#else
    for (int y = 0; y < height; ++y) {
        const auto* row = gray + static_cast<std::size_t>(y) * stride;
        const auto* above = y ? row - stride : nullptr;
        for (int x = 0; x < width; ++x) {
            summary.minimum = std::min(summary.minimum,row[x]);
            summary.maximum = std::max(summary.maximum,row[x]);
            summary.has_strong_edge |=
                (x && std::abs(static_cast<int>(row[x])-row[x-1]) >= delta) ||
                (x >= 2 && std::abs(static_cast<int>(row[x])-row[x-2]) >= delta) ||
                (x >= 4 && std::abs(static_cast<int>(row[x])-row[x-4]) >= delta) ||
                (above && std::abs(static_cast<int>(row[x])-above[x]) >= delta) ||
                (y >= 2 && std::abs(static_cast<int>(row[x])-(row-static_cast<std::size_t>(2)*stride)[x]) >= delta) ||
                (y >= 4 && std::abs(static_cast<int>(row[x])-(row-static_cast<std::size_t>(4)*stride)[x]) >= delta);
        }
    }
#endif
    summary.complete = true;
    return summary;
}

// Gate dedicato al detector QR attuale: il suo preflight controlla differenze
// luminanza >= delta su coppie a distanza 2, campionate su una griglia 2x2.
// Qui le stesse coppie sono controllate su TUTTI i pixel. Se non c'e' bordo,
// minimum/maximum sono esatti sull'intero frame (complete=true). Se trova un
// bordo termina subito (complete=false); in tal caso NON usare span().
inline Gray8EdgeSummary summarize_until_strong_gray8(const std::uint8_t* gray,
                                                      int width, int height, int stride,
                                                      std::uint8_t delta = 8) noexcept {
    Gray8EdgeSummary summary;
    if (!gray || width <= 0 || height <= 0 || stride < width || delta == 0) return summary;
    summary.valid = true;
#if MIRAOCR_PREDICT_SSE2
    __m128i min_vector = _mm_set1_epi8(static_cast<char>(0xff));
    __m128i max_vector = _mm_setzero_si128();
    const __m128i subtract = _mm_set1_epi8(static_cast<char>(delta-1));
    const __m128i zero = _mm_setzero_si128();
    for (int y = 0; y < height; ++y) {
        const auto* row = gray + static_cast<std::size_t>(y)*stride;
        const auto* above2 = y >= 2 ? row-static_cast<std::size_t>(2)*stride : nullptr;
        int x = 2;
        for (; x+15 < width; x += 16) {
            const __m128i pixels = _mm_loadu_si128(reinterpret_cast<const __m128i*>(row+x));
            min_vector = _mm_min_epu8(min_vector,pixels);
            max_vector = _mm_max_epu8(max_vector,pixels);
            const __m128i left2 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(row+x-2));
            __m128i difference = _mm_or_si128(_mm_subs_epu8(pixels,left2),
                                              _mm_subs_epu8(left2,pixels));
            if (above2) {
                const __m128i up2 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(above2+x));
                difference = _mm_or_si128(difference,
                    _mm_or_si128(_mm_subs_epu8(pixels,up2),_mm_subs_epu8(up2,pixels)));
            }
            const __m128i positive = _mm_subs_epu8(difference,subtract);
            if (_mm_movemask_epi8(_mm_cmpeq_epi8(positive,zero)) != 0xffff) {
                summary.has_strong_edge = true;
                return summary;
            }
        }
        for (; x < width; ++x) {
            summary.minimum = std::min(summary.minimum,row[x]);
            summary.maximum = std::max(summary.maximum,row[x]);
            if (std::abs(static_cast<int>(row[x])-row[x-2]) >= delta ||
                (above2 && std::abs(static_cast<int>(row[x])-above2[x]) >= delta)) {
                summary.has_strong_edge = true;
                return summary;
            }
        }
        for (int first = 0; first < std::min(width,2); ++first) {
            summary.minimum = std::min(summary.minimum,row[first]);
            summary.maximum = std::max(summary.maximum,row[first]);
            if (above2 && std::abs(static_cast<int>(row[first])-above2[first]) >= delta) {
                summary.has_strong_edge = true;
                return summary;
            }
        }
    }
    alignas(16) std::uint8_t min_bytes[16], max_bytes[16];
    _mm_store_si128(reinterpret_cast<__m128i*>(min_bytes),min_vector);
    _mm_store_si128(reinterpret_cast<__m128i*>(max_bytes),max_vector);
    for (int i = 0; i < 16; ++i) {
        summary.minimum = std::min(summary.minimum,min_bytes[i]);
        summary.maximum = std::max(summary.maximum,max_bytes[i]);
    }
#else
    for (int y = 0; y < height; ++y) {
        const auto* row = gray + static_cast<std::size_t>(y)*stride;
        const auto* above2 = y >= 2 ? row-static_cast<std::size_t>(2)*stride : nullptr;
        for (int x = 0; x < width; ++x) {
            summary.minimum = std::min(summary.minimum,row[x]);
            summary.maximum = std::max(summary.maximum,row[x]);
            if ((x >= 2 && std::abs(static_cast<int>(row[x])-row[x-2]) >= delta) ||
                (above2 && std::abs(static_cast<int>(row[x])-above2[x]) >= delta)) {
                summary.has_strong_edge = true;
                return summary;
            }
        }
    }
#endif
    summary.complete = true;
    return summary;
}

struct PredictedRegion {
    int x = 0, y = 0, width = 0, height = 0;
    std::vector<std::string> formats; // indizio facoltativo; scan all-format e' piu' conservativo
};

struct FramePredictionPlan {
    bool full_scan = true;
    bool scene_changed = false;
    unsigned changed_tiles = 0;
    std::vector<PredictedRegion> regions;
};

class FramePredictor {
public:
    explicit FramePredictor(unsigned full_refresh_every = 8, int tile_side = 32)
        : refresh_every_(std::max(1u, full_refresh_every)),
          tile_side_(std::clamp(tile_side, 16, 64)) {}

    // Chiamare prima di decodificare il frame. previous_tracks e' il risultato
    // dell'ultimo update del Tracker; la funzione propone ROI o scansione piena.
    // Se full_scan==false, il chiamante DEVE decodificare ciascuna ROI.
    FramePredictionPlan plan(const Frame& frame, const std::vector<Code>& previous_tracks,
                             std::int64_t timestamp_ms) {
        FramePredictionPlan result;
        if (!frame.data || frame.width <= 0 || frame.height <= 0) { reset(); return result; }
        const int bpp = bytes_per_pixel(frame.format);
        if (bpp == 0 || frame.width > std::numeric_limits<int>::max() / bpp) { reset(); return result; }
        const int stride = frame.stride ? frame.stride : frame.width * bpp;
        if (stride < frame.width * bpp) { reset(); return result; }
        const bool changed_shape = frame.width != last_width_ || frame.height != last_height_ ||
                                   frame.format != last_format_;
        const bool reversed_time = last_timestamp_ms_ >= 0 && timestamp_ms < last_timestamp_ms_;
        if (changed_shape || reversed_time) reset();

        edge_matrix(frame, stride, scratch_edges_);
        const auto& current = scratch_edges_;
        const bool have_previous = !last_edges_.empty() && last_edges_.size() == current.size();
        update_tracks(previous_tracks, frame.width, frame.height, timestamp_ms);
        result.regions = regions_from_tracks(frame.width, frame.height, timestamp_ms);
        const std::uint64_t full_area = static_cast<std::uint64_t>(frame.width) * frame.height;
        std::uint64_t roi_area = 0;
        for (const auto& region : result.regions)
            roi_area += static_cast<std::uint64_t>(region.width) * region.height;

        unsigned changed = 0, uncovered = 0;
        if (have_previous) {
            const int columns = (frame.width + tile_side_ - 1) / tile_side_;
            for (std::size_t i = 0; i < current.size(); ++i) {
                const auto horizontal = current[i].horizontal ^ last_edges_[i].horizontal;
                const auto vertical = current[i].vertical ^ last_edges_[i].vertical;
                const unsigned difference = popcount(horizontal) + popcount(vertical);
                const unsigned present = popcount(current[i].horizontal) + popcount(current[i].vertical);
                if (difference < 4 || present < 4) continue;
                ++changed;
                const int tx = static_cast<int>(i % columns);
                const int ty = static_cast<int>(i / columns);
                const int cx = std::min(frame.width - 1, tx * tile_side_ + tile_side_/2);
                const int cy = std::min(frame.height - 1, ty * tile_side_ + tile_side_/2);
                if (!inside_any(cx,cy,result.regions)) ++uncovered;
            }
        }
        result.changed_tiles = changed;
        result.scene_changed = have_previous &&
            (uncovered >= 2 || changed > std::max<unsigned>(8, static_cast<unsigned>(current.size()/6)));
        const bool refresh_due = frames_since_full_ >= refresh_every_ - 1;
        result.full_scan = !have_previous || result.regions.empty() ||
            result.scene_changed || refresh_due || roi_area > (full_area * 85) / 100;
        if (result.full_scan) {
            result.regions.clear();
            frames_since_full_ = 0;
        } else {
            ++frames_since_full_;
        }
        last_edges_.swap(scratch_edges_);
        last_width_ = frame.width;
        last_height_ = frame.height;
        last_format_ = frame.format;
        last_timestamp_ms_ = timestamp_ms;
        return result;
    }

    void reset() {
        last_edges_.clear();
        scratch_edges_.clear();
        tracks_.clear();
        last_width_ = last_height_ = 0;
        last_timestamp_ms_ = -1;
        frames_since_full_ = 0;
    }

private:
    struct TileEdges { std::uint64_t horizontal = 0, vertical = 0; };
    struct TrackedBox {
        std::string format, text;
        double x = 0, y = 0, w = 0, h = 0;
        double vx = 0, vy = 0; // pixel per millisecondo
        std::int64_t timestamp_ms = 0;
    };

    static int bytes_per_pixel(PixelFormat format) {
        switch (format) {
        case PixelFormat::Gray8: return 1;
        case PixelFormat::RGB24: return 3;
        case PixelFormat::RGBA32: return 4;
        }
        return 0;
    }

    static std::uint8_t pixel(const Frame& frame, int stride, int x, int y) {
        const int bpp = bytes_per_pixel(frame.format);
        const auto* p = frame.data + static_cast<std::size_t>(y) * stride + static_cast<std::size_t>(x) * bpp;
        if (frame.format == PixelFormat::Gray8) return p[0];
        return static_cast<std::uint8_t>((77u * p[0] + 150u * p[1] + 29u * p[2]) >> 8);
    }

    static unsigned popcount(std::uint64_t value) {
#if defined(__GNUC__) || defined(__clang__)
        return static_cast<unsigned>(__builtin_popcountll(value));
#else
        unsigned result = 0;
        while (value) { value &= value - 1; ++result; }
        return result;
#endif
    }

    void edge_matrix(const Frame& frame, int stride, std::vector<TileEdges>& matrix) const {
        const int columns = (frame.width + tile_side_ - 1) / tile_side_;
        const int rows = (frame.height + tile_side_ - 1) / tile_side_;
        matrix.assign(static_cast<std::size_t>(columns) * rows, TileEdges{});
        std::array<std::uint8_t, 64> samples{};
        for (int ty = 0; ty < rows; ++ty) for (int tx = 0; tx < columns; ++tx) {
            const int x0 = tx * tile_side_, y0 = ty * tile_side_;
            const int tw = std::min(tile_side_, frame.width - x0);
            const int th = std::min(tile_side_, frame.height - y0);
            std::uint8_t minimum = 255, maximum = 0;
            for (int sy = 0; sy < 8; ++sy) for (int sx = 0; sx < 8; ++sx) {
                const int x = x0 + std::min(tw - 1, ((2*sx+1) * tw) / 16);
                const int y = y0 + std::min(th - 1, ((2*sy+1) * th) / 16);
                const auto value = pixel(frame,stride,x,y);
                samples[static_cast<std::size_t>(sy*8+sx)] = value;
                minimum = std::min(minimum,value);
                maximum = std::max(maximum,value);
            }
            if (static_cast<int>(maximum) - minimum < 12) continue;
            const int threshold = (static_cast<int>(minimum)+maximum)/2;
            TileEdges edges;
            for (int sy = 0; sy < 8; ++sy) for (int sx = 0; sx < 8; ++sx) {
                const int value = samples[static_cast<std::size_t>(sy*8+sx)];
                if (sx) {
                    const int left = samples[static_cast<std::size_t>(sy*8+sx-1)];
                    if (((value < threshold) ^ (left < threshold)) && std::abs(value-left) >= 8)
                        edges.horizontal |= std::uint64_t{1} << (sy*7+sx-1);
                }
                if (sy) {
                    const int up = samples[static_cast<std::size_t>((sy-1)*8+sx)];
                    if (((value < threshold) ^ (up < threshold)) && std::abs(value-up) >= 8)
                        edges.vertical |= std::uint64_t{1} << ((sy-1)*8+sx);
                }
            }
            matrix[static_cast<std::size_t>(ty)*columns+tx] = edges;
        }
    }

    void update_tracks(const std::vector<Code>& codes, int width, int height, std::int64_t now_ms) {
        std::vector<TrackedBox> next;
        next.reserve(std::min<std::size_t>(codes.size(),48));
        std::vector<bool> used(tracks_.size(),false);
        for (const auto& code : codes) {
            if (next.size() >= 48) break;
            if (code.text.empty() || code.format.empty() || code.box.w <= 0 || code.box.h <= 0) continue;
            TrackedBox track;
            track.format = code.format; track.text = code.text;
            track.x = std::clamp(code.box.x,0.0,1.0)*width;
            track.y = std::clamp(code.box.y,0.0,1.0)*height;
            track.w = std::clamp(code.box.w,0.0,1.0)*width;
            track.h = std::clamp(code.box.h,0.0,1.0)*height;
            track.timestamp_ms = now_ms;
            const double cx = track.x+track.w*0.5, cy = track.y+track.h*0.5;
            std::size_t closest = tracks_.size();
            double best = std::numeric_limits<double>::infinity();
            for (std::size_t i = 0; i < tracks_.size(); ++i) {
                if (used[i] || tracks_[i].format != track.format || tracks_[i].text != track.text) continue;
                const double dx = cx - (tracks_[i].x+tracks_[i].w*0.5);
                const double dy = cy - (tracks_[i].y+tracks_[i].h*0.5);
                const double distance = dx*dx+dy*dy;
                if (distance < best) { best = distance; closest = i; }
            }
            const double radius = std::max({track.w,track.h,48.0})*1.8;
            if (closest < tracks_.size() && best < radius*radius) {
                const auto& prior = tracks_[closest];
                const auto delta_ms = std::max<std::int64_t>(1,now_ms-prior.timestamp_ms);
                const double measured_x = (cx-(prior.x+prior.w*0.5))/delta_ms;
                const double measured_y = (cy-(prior.y+prior.h*0.5))/delta_ms;
                track.vx = std::clamp(prior.vx*0.5+measured_x*0.5,-1.0,1.0);
                track.vy = std::clamp(prior.vy*0.5+measured_y*0.5,-1.0,1.0);
                used[closest] = true;
            }
            next.push_back(std::move(track));
        }
        tracks_ = std::move(next);
    }

    std::vector<PredictedRegion> regions_from_tracks(int width, int height,
                                                      std::int64_t timestamp_ms) const {
        std::vector<PredictedRegion> regions;
        regions.reserve(tracks_.size());
        for (const auto& code : tracks_) {
            const double lead = std::clamp<double>(timestamp_ms-last_timestamp_ms_,0,100);
            const double dx = code.vx*lead, dy = code.vy*lead;
            const double pad_x = std::max(24.0,code.w*0.30+std::abs(dx)*2.0);
            const double pad_y = std::max(24.0,code.h*0.45+std::abs(dy)*2.0);
            const int x0 = std::clamp(static_cast<int>(std::floor(code.x+dx-pad_x)),0,width);
            const int y0 = std::clamp(static_cast<int>(std::floor(code.y+dy-pad_y)),0,height);
            const int x1 = std::clamp(static_cast<int>(std::ceil(code.x+code.w+dx+pad_x)),0,width);
            const int y1 = std::clamp(static_cast<int>(std::ceil(code.y+code.h+dy+pad_y)),0,height);
            if (x1-x0 < 16 || y1-y0 < 16) continue;
            regions.push_back({x0,y0,x1-x0,y1-y0,{code.format}});
        }
        // Fondi solo rettangoli sovrapposti; non unire codici lontani.
        bool merged = true;
        while (merged) {
            merged = false;
            for (std::size_t i = 0; i < regions.size() && !merged; ++i)
                for (std::size_t j = i+1; j < regions.size(); ++j) {
                    auto& a = regions[i]; const auto& b = regions[j];
                    const int ix = std::min(a.x+a.width,b.x+b.width)-std::max(a.x,b.x);
                    const int iy = std::min(a.y+a.height,b.y+b.height)-std::max(a.y,b.y);
                    if (ix <= 0 || iy <= 0) continue;
                    const int x0=std::min(a.x,b.x), y0=std::min(a.y,b.y);
                    const int x1=std::max(a.x+a.width,b.x+b.width);
                    const int y1=std::max(a.y+a.height,b.y+b.height);
                    a.x=x0; a.y=y0; a.width=x1-x0; a.height=y1-y0;
                    for (const auto& format : b.formats)
                        if (std::find(a.formats.begin(),a.formats.end(),format)==a.formats.end())
                            a.formats.push_back(format);
                    regions.erase(regions.begin()+static_cast<std::ptrdiff_t>(j));
                    merged=true;
                    break;
                }
        }
        return regions;
    }

    static bool inside_any(int x, int y, const std::vector<PredictedRegion>& regions) {
        for (const auto& r : regions)
            if (x >= r.x && x < r.x+r.width && y >= r.y && y < r.y+r.height) return true;
        return false;
    }

    std::vector<TileEdges> last_edges_;
    std::vector<TileEdges> scratch_edges_;
    std::vector<TrackedBox> tracks_;
    int last_width_ = 0, last_height_ = 0;
    PixelFormat last_format_ = PixelFormat::Gray8;
    std::int64_t last_timestamp_ms_ = -1;
    unsigned frames_since_full_ = 0;
    unsigned refresh_every_;
    int tile_side_;
};

} // namespace miraOCR::detail

#undef MIRAOCR_PREDICT_SSE2
