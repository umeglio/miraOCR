#pragma once

// Lettura fotografica opzionale EAN/UPC. Includere dopo linear_native.hpp.
// Usa soltanto codice del progetto e STL; non modifica il percorso normale.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace miraOCR::detail {
namespace linear_photo_detail {

struct Band { int first = 0, last = 0; };

struct RowHit {
    std::string format, text;
    int from = 0, to = 0, y = 0, threshold = 0, bar_along = 0;
    double confidence = 0;
};

inline bool same_row_symbol(const RowHit& a, const RowHit& b) {
    if (a.format != b.format || a.text != b.text) return false;
    const int overlap = std::max(0, std::min(a.to,b.to)-std::max(a.from,b.from));
    const int smaller = std::min(a.to-a.from,b.to-b.from);
    return smaller > 0 && overlap*5 >= smaller*3;
}

inline bool same_horizontal_symbol(const LinearHit& a, const LinearHit& b) {
    if (a.format != b.format || a.text != b.text) return false;
    const double overlap_x = std::max(0.0,std::min(a.x+a.w,b.x+b.w)-std::max(a.x,b.x));
    const double smaller_w = std::min(a.w,b.w);
    return smaller_w > 0 && overlap_x >= smaller_w*0.6;
}

inline bool same_image_symbol(const LinearHit& a, const LinearHit& b) {
    if (!same_horizontal_symbol(a,b)) return false;
    const double overlap_y = std::max(0.0,std::min(a.y+a.h,b.y+b.h)-std::max(a.y,b.y));
    const double smaller_h = std::min(a.h,b.h);
    return smaller_h > 0 && overlap_y >= smaller_h*0.3;
}

inline std::vector<RowHit> decode_row(const std::uint8_t* gray, int width, int stride,
                                      int y, int percent) {
    std::vector<RowHit> hits;
    const auto* row = gray+static_cast<std::size_t>(y)*stride;
    int low = 255, high = 0;
    for (int x = 0; x < width; ++x) {
        low = std::min(low,static_cast<int>(row[x]));
        high = std::max(high,static_cast<int>(row[x]));
    }
    if (high-low < 16) return hits;
    const int threshold = low+(high-low)*percent/100;
    std::vector<std::uint8_t> bits(static_cast<std::size_t>(width));
    for (int x = 0; x < width; ++x) bits[static_cast<std::size_t>(x)] = row[x] < threshold;
    const auto runs = linear_detail::make_runs(bits);
    for (std::size_t offset = 0; offset < runs.width.size(); ++offset) {
        if (!runs.color[offset]) continue;
        linear_detail::Decoded decoded;
        // Il primo formato valido sulla stessa guardia ha la precedenza.
        const bool valid = linear_detail::decode_ean13(runs,offset,decoded) ||
                           linear_detail::decode_ean8(runs,offset,decoded) ||
                           linear_detail::decode_upce(runs,offset,decoded);
        if (!valid) continue;
        hits.push_back({std::move(decoded.format),std::move(decoded.text),
                        decoded.from,decoded.to,y,threshold,
                        runs.start[offset]+runs.width[offset]/2,decoded.confidence});
    }
    return hits;
}

inline std::vector<Band> candidate_bands(const std::uint8_t* gray, int width,
                                          int height, int stride) {
    std::vector<Band> bands;
    for (int y = 0; y < height;) {
        if (axis_edge_score(gray,width,height,stride,true,y) < 40) { ++y; continue; }
        int last = y;
        while (last+1 < height &&
               axis_edge_score(gray,width,height,stride,true,last+1) >= 40) ++last;
        if (last-y+1 >= 3) bands.push_back({y,last});
        y = last+1;
    }
    std::stable_sort(bands.begin(),bands.end(),[](const Band& a,const Band& b) {
        return a.last-a.first > b.last-b.first;
    });
    return bands;
}

inline bool overlaps_existing(const LinearHit& hit, const std::vector<LinearHit>& existing) {
    for (const auto& prior : existing)
        if (same_image_symbol(hit,prior)) return true;
    return false;
}

} // namespace linear_photo_detail

// max_codes limita il totale existing_hits + extra. Le coordinate sono pixel.
inline std::vector<LinearHit> scan_linear_photo_extra(const std::uint8_t* gray,
    int width, int height, int stride, unsigned max_codes,
    const std::vector<LinearHit>& existing_hits) {
    std::vector<LinearHit> extra;
    if (!gray || width < 95 || height < 8 || stride < width || max_codes == 0 ||
        existing_hits.size() >= max_codes) return extra;
    const auto bands = linear_photo_detail::candidate_bands(gray,width,height,stride);
    std::vector<std::size_t> extra_band_ids;
    for (std::size_t band_id = 0; band_id < bands.size(); ++band_id) {
        const auto& band = bands[band_id];
        const int length = band.last-band.first+1;
        for (int sample = 0; sample < 13; ++sample) {
            const int y = band.first+(2*sample+1)*length/26;
            for (int percent : {50,47}) {
                const auto row_hits = linear_photo_detail::decode_row(gray,width,stride,y,percent);
                for (const auto& candidate : row_hits) {
                    bool confirmed = false;
                    for (int neighbor : {y-1,y+1}) {
                        if (neighbor < 0 || neighbor >= height) continue;
                        for (const auto& other : linear_photo_detail::decode_row(
                                 gray,width,stride,neighbor,percent))
                            if (linear_photo_detail::same_row_symbol(candidate,other)) {
                                confirmed = true; break;
                            }
                        if (confirmed) break;
                    }
                    if (!confirmed) continue;
                    const auto extent = linear_detail::bar_cross_extent(
                        gray,width,height,stride,true,false,candidate.bar_along,y,
                        candidate.threshold,2);
                    LinearHit hit;
                    hit.format = candidate.format; hit.text = candidate.text;
                    hit.x = candidate.from; hit.w = candidate.to-candidate.from;
                    hit.y = extent.first; hit.h = extent.second-extent.first+1;
                    hit.confidence = candidate.confidence;
                    if (hit.w <= 0 || hit.h <= 0 ||
                        linear_photo_detail::overlaps_existing(hit,existing_hits)) continue;
                    bool duplicate = false;
                    for (std::size_t i = 0; i < extra.size(); ++i)
                        if (linear_photo_detail::same_image_symbol(hit,extra[i]) ||
                            (extra_band_ids[i] == band_id &&
                             linear_photo_detail::same_horizontal_symbol(hit,extra[i]))) {
                            duplicate = true; break;
                        }
                    if (duplicate) continue;
                    extra.push_back(std::move(hit));
                    extra_band_ids.push_back(band_id);
                    if (existing_hits.size()+extra.size() >= max_codes) return extra;
                }
            }
        }
    }
    return extra;
}

} // namespace miraOCR::detail
