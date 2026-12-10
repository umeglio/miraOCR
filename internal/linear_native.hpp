#pragma once

// Lettori lineari interni miraOCR. Il formato delle barre è quello di GS1
// EAN/UPC e ISO/IEC 15417 Code 128; implementazione autonoma, STL soltanto.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <utility>
#include <vector>
#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#include <emmintrin.h>
#endif

namespace miraOCR::detail {

struct LinearHit {
    std::string format, text;
    double x = 0, y = 0, w = 0, h = 0, confidence = 1;
};

namespace linear_detail {

constexpr int kL[10][4] = {
    {3,2,1,1},{2,2,2,1},{2,1,2,2},{1,4,1,1},{1,1,3,2},
    {1,2,3,1},{1,1,1,4},{1,3,1,2},{1,2,1,3},{3,1,1,2}
};
constexpr int kG[10][4] = {
    {1,1,2,3},{1,2,2,2},{2,2,1,2},{1,1,4,1},{2,3,1,1},
    {1,3,2,1},{4,1,1,1},{2,1,3,1},{3,1,2,1},{2,1,1,3}
};
constexpr const char* kEan13Parity[10] = {
    "LLLLLL","LLGLGG","LLGGLG","LLGGGL","LGLLGG",
    "LGGLLG","LGGGLL","LGLGLG","LGLGGL","LGGLGL"
};
// UPC-E number system 0; number system 1 exchanges A and B.
constexpr const char* kUpceParity0[10] = {
    "GGGLLL","GGLGLL","GGLLGL","GGLLLG","GLGGLL",
    "GLLGGL","GLLLGG","GLGLGL","GLGLLG","GLLGLG"
};

// La tabella di moduli Code 128 proviene dall'encoder miraNET
// instances/site1/public/js/print-layouts.js; nessuna libreria esterna.
constexpr const char* kCode128[107] = {
    "212222","222122","222221","121223","121322","131222","122213","122312","132212","221213",
    "221312","231212","112232","122132","122231","113222","123122","123221","223211","221132",
    "221231","213212","223112","312131","311222","321122","321221","312212","322112","322211",
    "212123","212321","232121","111323","131123","131321","112313","132113","132311","211313",
    "231113","231311","112133","112331","132131","113123","113321","133121","313121","211331",
    "231131","213113","213311","213131","311123","311321","331121","312113","312311","332111",
    "314111","221411","431111","111224","111422","121124","121421","141122","141221","112214",
    "112412","122114","122411","142112","142211","241211","221114","413111","241112","134111",
    "111242","121142","121241","114212","124112","124211","411212","421112","421211","212141",
    "214121","412121","111143","111341","131141","114113","114311","411113","411311","113141",
    "114131","311141","411131","211412","211214","211232","2331112"
};

// Dati dell'encoder Code 39 miraNET (n=1, w=3 moduli).
constexpr std::array<std::pair<char,const char*>,44> kCode39 = {{
    {'0',"nnnwwnwnn"},{'1',"wnnwnnnnw"},{'2',"nnwwnnnnw"},{'3',"wnwwnnnnn"},
    {'4',"nnnwwnnnw"},{'5',"wnnwwnnnn"},{'6',"nnwwwnnnn"},{'7',"nnnwnnwnw"},
    {'8',"wnnwnnwnn"},{'9',"nnwwnnwnn"},{'A',"wnnnnwnnw"},{'B',"nnwnnwnnw"},
    {'C',"wnwnnwnnn"},{'D',"nnnnwwnnw"},{'E',"wnnnwwnnn"},{'F',"nnwnwwnnn"},
    {'G',"nnnnnwwnw"},{'H',"wnnnnwwnn"},{'I',"nnwnnwwnn"},{'J',"nnnnwwwnn"},
    {'K',"wnnnnnnww"},{'L',"nnwnnnnww"},{'M',"wnwnnnnwn"},{'N',"nnnnwnnww"},
    {'O',"wnnnwnnwn"},{'P',"nnwnwnnwn"},{'Q',"nnnnnnwww"},{'R',"wnnnnnwwn"},
    {'S',"nnwnnnwwn"},{'T',"nnnnwnwwn"},{'U',"wwnnnnnnw"},{'V',"nwwnnnnnw"},
    {'W',"wwwnnnnnn"},{'X',"nwnnwnnnw"},{'Y',"wwnnwnnnn"},{'Z',"nwwnwnnnn"},
    {'-',"nwnnnnwnw"},{'.',"wwnnnnwnn"},{' ',"nwwnnnwnn"},{'$',"nwnwnwnnn"},
    {'/',"nwnwnnnwn"},{'+',"nwnnnwnwn"},{'%',"nnnwnwnwn"},{'*',"nwnnwnwnn"}
}};

struct Runs {
    std::vector<int> width, start;
    std::vector<std::uint8_t> color;
};

struct Decoded {
    std::string format, text;
    int from = 0, to = 0;
    double confidence = 1.0;
};

inline double error(const Runs& runs, size_t offset, const char* pattern, int count) {
    if (offset + static_cast<size_t>(count) > runs.width.size()) return 1e9;
    int actual_sum = 0, expected_sum = 0;
    for (int i = 0; i < count; ++i) {
        actual_sum += runs.width[offset + static_cast<size_t>(i)];
        expected_sum += pattern[i] - '0';
    }
    if (actual_sum <= 0 || expected_sum <= 0) return 1e9;
    double total = 0, worst = 0;
    for (int i = 0; i < count; ++i) {
        const double difference = std::abs(runs.width[offset + static_cast<size_t>(i)] *
                                           static_cast<double>(expected_sum) / actual_sum - (pattern[i] - '0'));
        total += difference;
        worst = std::max(worst, difference);
    }
    if (worst > 1.25) return 1e9;
    return total / expected_sum;
}

inline double guard_error(const Runs& runs, size_t offset, int count) {
    return error(runs, offset, count == 5 ? "11111" : count == 6 ? "111111" : "111", count);
}

inline bool digit(const Runs& runs, size_t offset, const int table[10][4], int& value, double& out_error) {
    if (offset + 4 > runs.width.size()) return false;
    int sum = 0;
    for (int j = 0; j < 4; ++j) sum += runs.width[offset + static_cast<size_t>(j)];
    if (!sum) return false;
    out_error = 1e9; value = -1;
    for (int d = 0; d < 10; ++d) {
        double delta = 0, worst = 0;
        for (int j = 0; j < 4; ++j) {
            const double x = std::abs(runs.width[offset + static_cast<size_t>(j)] * 7.0 / sum - table[d][j]);
            delta += x; worst = std::max(worst, x);
        }
        const double score = worst > 1.1 ? 1e9 : delta / 7.0;
        if (score < out_error) { out_error = score; value = d; }
    }
    return value >= 0 && out_error < 0.40;
}

inline int check_ean13(const std::string& value) {
    if (value.size() < 12) return -1;
    int sum = 0;
    for (int i = 0; i < 12; ++i) sum += (value[static_cast<size_t>(i)] - '0') * (i % 2 ? 3 : 1);
    return (10 - sum % 10) % 10;
}

inline int check_ean8(const std::string& value) {
    if (value.size() < 7) return -1;
    int sum = 0;
    for (int i = 0; i < 7; ++i) sum += (value[static_cast<size_t>(i)] - '0') * (i % 2 ? 1 : 3);
    return (10 - sum % 10) % 10;
}

inline int check_upca(const std::string& value) {
    if (value.size() < 11) return -1;
    int sum = 0;
    for (int i = 0; i < 11; ++i) sum += (value[static_cast<size_t>(i)] - '0') * (i % 2 ? 1 : 3);
    return (10 - sum % 10) % 10;
}

inline bool quiet_before(const Runs& runs, size_t offset, double unit, double modules) {
    return offset == 0 || (runs.color[offset-1] == 0 && runs.width[offset-1] >= unit * modules);
}

inline bool quiet_after(const Runs& runs, size_t end, double unit, double modules) {
    return end >= runs.width.size() || (runs.color[end] == 0 && runs.width[end] >= unit * modules);
}

inline bool decode_ean13(const Runs& runs, size_t offset, Decoded& out) {
    if (offset + 59 > runs.width.size() || runs.color[offset] != 1) return false;
    const double start_score = guard_error(runs,offset,3);
    const double start_unit = (runs.width[offset]+runs.width[offset+1]+runs.width[offset+2])/3.0;
    if (start_score > 0.42 || !quiet_before(runs,offset,start_unit,3)) return false;
    int total = 0;
    for (size_t i = offset; i < offset+59; ++i) total += runs.width[i];
    const double unit = total / 95.0;
    if (unit < 0.65 || total < 58 || !quiet_before(runs, offset, unit, 3) ||
        !quiet_after(runs, offset+59, unit, 3)) return false;
    double score = start_score + guard_error(runs, offset+27, 5) + guard_error(runs, offset+56, 3);
    if (score > 1.0) return false;
    std::string value(13, '0'), parity(6, 'L');
    for (int i = 0; i < 6; ++i) {
        int l = -1, g = -1; double el = 1e9, eg = 1e9;
        const auto pos = offset + 3 + static_cast<size_t>(4*i);
        const bool ok_l = digit(runs, pos, kL, l, el);
        const bool ok_g = digit(runs, pos, kG, g, eg);
        if (!ok_l && !ok_g) return false;
        const bool choose_g = ok_g && (!ok_l || eg < el);
        value[static_cast<size_t>(i+1)] = static_cast<char>('0' + (choose_g ? g : l));
        parity[static_cast<size_t>(i)] = choose_g ? 'G' : 'L';
        score += std::min(el, eg);
    }
    int first = -1;
    for (int i = 0; i < 10; ++i) if (parity == kEan13Parity[i]) { first = i; break; }
    if (first < 0) return false;
    value[0] = static_cast<char>('0' + first);
    for (int i = 0; i < 6; ++i) {
        int d = -1; double e = 1e9;
        if (!digit(runs, offset+32+static_cast<size_t>(4*i), kL, d, e)) return false;
        value[static_cast<size_t>(i+7)] = static_cast<char>('0' + d); score += e;
    }
    if (check_ean13(value) != value[12]-'0') return false;
    out = {value[0] == '0' ? "upc_a" : "ean_13", value[0] == '0' ? value.substr(1) : value,
           runs.start[offset], runs.start[offset+58]+runs.width[offset+58],
           std::clamp(0.99-score/20.0, 0.3, 0.999)};
    return true;
}

inline bool decode_ean8(const Runs& runs, size_t offset, Decoded& out) {
    if (offset + 43 > runs.width.size() || runs.color[offset] != 1) return false;
    const double start_score = guard_error(runs,offset,3);
    const double start_unit = (runs.width[offset]+runs.width[offset+1]+runs.width[offset+2])/3.0;
    if (start_score > 0.42 || !quiet_before(runs,offset,start_unit,3)) return false;
    int total = 0;
    for (size_t i = offset; i < offset+43; ++i) total += runs.width[i];
    const double unit = total / 67.0;
    if (unit < 0.65 || total < 44 || !quiet_before(runs, offset, unit, 3) ||
        !quiet_after(runs, offset+43, unit, 3)) return false;
    double score = start_score + guard_error(runs, offset+19, 5) + guard_error(runs, offset+40, 3);
    if (score > 0.75) return false;
    std::string value(8, '0');
    for (int i = 0; i < 4; ++i) {
        int d = -1; double e = 1e9;
        if (!digit(runs, offset+3+static_cast<size_t>(4*i), kL, d, e)) return false;
        value[static_cast<size_t>(i)] = static_cast<char>('0'+d); score += e;
    }
    for (int i = 0; i < 4; ++i) {
        int d = -1; double e = 1e9;
        if (!digit(runs, offset+24+static_cast<size_t>(4*i), kL, d, e)) return false;
        value[static_cast<size_t>(i+4)] = static_cast<char>('0'+d); score += e;
    }
    if (check_ean8(value) != value[7]-'0') return false;
    out = {"ean_8", value, runs.start[offset], runs.start[offset+42]+runs.width[offset+42],
           std::clamp(0.99-score/16.0, 0.3, 0.999)};
    return true;
}

inline std::string upce_expand_data(int number_system, const std::string& six) {
    const char last = six[5];
    const std::string prefix(1, static_cast<char>('0'+number_system));
    if (last <= '2') return prefix + six.substr(0,2) + last + "00" + "00" + six.substr(2,3);
    if (last == '3') return prefix + six.substr(0,3) + "00" + "000" + six.substr(3,2);
    if (last == '4') return prefix + six.substr(0,4) + "0" + "0000" + six.substr(4,1);
    return prefix + six.substr(0,5) + "0000" + last;
}

inline bool decode_upce(const Runs& runs, size_t offset, Decoded& out) {
    if (offset + 33 > runs.width.size() || runs.color[offset] != 1) return false;
    const double start_score = guard_error(runs,offset,3);
    const double start_unit = (runs.width[offset]+runs.width[offset+1]+runs.width[offset+2])/3.0;
    if (start_score > 0.42 || !quiet_before(runs,offset,start_unit,3)) return false;
    int total = 0;
    for (size_t i = offset; i < offset+33; ++i) total += runs.width[i];
    const double unit = total / 51.0;
    if (unit < 0.65 || total < 35 || !quiet_before(runs, offset, unit, 3) ||
        !quiet_after(runs, offset+33, unit, 3)) return false;
    double score = start_score + guard_error(runs, offset+27, 6);
    if (score > 0.55 || runs.color[offset+27] != 0) return false;
    std::string six(6, '0'), parity(6, 'L');
    for (int i = 0; i < 6; ++i) {
        int l = -1, g = -1; double el = 1e9, eg = 1e9;
        const auto pos = offset+3+static_cast<size_t>(4*i);
        const bool ok_l = digit(runs, pos, kL, l, el);
        const bool ok_g = digit(runs, pos, kG, g, eg);
        if (!ok_l && !ok_g) return false;
        const bool choose_g = ok_g && (!ok_l || eg < el);
        six[static_cast<size_t>(i)] = static_cast<char>('0' + (choose_g ? g : l));
        parity[static_cast<size_t>(i)] = choose_g ? 'G' : 'L';
        score += std::min(el, eg);
    }
    int number_system = -1, check = -1;
    for (int n = 0; n <= 1; ++n) {
        for (int c = 0; c < 10; ++c) {
            bool matches = true;
            for (int i = 0; i < 6; ++i) {
                const char expected = kUpceParity0[c][i];
                if (parity[static_cast<size_t>(i)] != (n == 0 ? expected : (expected == 'G' ? 'L' : 'G'))) {
                    matches = false; break;
                }
            }
            if (matches) { number_system = n; check = c; break; }
        }
        if (number_system >= 0) break;
    }
    if (number_system < 0) return false;
    if (check_upca(upce_expand_data(number_system, six)) != check) return false;
    out = {"upc_e", std::to_string(number_system)+six+std::to_string(check),
           runs.start[offset], runs.start[offset+32]+runs.width[offset+32],
           std::clamp(0.99-score/13.0, 0.3, 0.999)};
    return true;
}

inline bool code128_symbol(const Runs& runs, size_t offset, int first, int last, int& code, double& score) {
    score = 1e9; code = -1;
    if (offset+6 > runs.width.size() || runs.color[offset] != 1) return false;
    int observed_sum = 0;
    int scaled[6];
    for (int j = 0; j < 6; ++j) observed_sum += runs.width[offset+static_cast<size_t>(j)];
    if (observed_sum <= 0) return false;
    for (int j = 0; j < 6; ++j) scaled[j] = runs.width[offset+static_cast<size_t>(j)] * 11;
    int best_error = std::numeric_limits<int>::max();
    double tie_score = 1e9;
    bool tie_score_valid = false;
    for (int i = first; i <= last; ++i) {
        int total = 0;
        bool valid = true;
        for (int j = 0; j < 6; ++j) {
            const int delta = std::abs(scaled[j] - (kCode128[i][j] - '0') * observed_sum);
            if (delta * 4 > observed_sum * 5) { valid = false; break; }
            total += delta;
            if (total > best_error) { valid = false; break; }
        }
        if (!valid) continue;
        if (total < best_error) {
            best_error = total;
            code = i;
            tie_score_valid = false;
        } else if (total == best_error) {
            if (!tie_score_valid) {
                tie_score = error(runs,offset,kCode128[code],6);
                tie_score_valid = true;
            }
            const double current = error(runs,offset,kCode128[i],6);
            if (current < tie_score) { code = i; tie_score = current; }
        }
    }
    if (code >= 0) score = tie_score_valid ? tie_score : error(runs,offset,kCode128[code],6);
    return code >= 0 && score < 0.29;
}

inline bool decode_code128_text(const std::vector<int>& codes, std::string& out) {
    if (codes.size() < 3) return false;
    int set = codes[0]-103; // A=0, B=1, C=2
    if (set < 0 || set > 2) return false;
    out.clear();
    for (size_t i = 1; i+1 < codes.size(); ++i) {
        const int c = codes[i];
        if (c == 102) { if (!out.empty()) out.push_back('\x1d'); continue; }
        if (c == 99) { set = 2; continue; }
        if (c == 100 && set != 1) { set = 1; continue; }
        if (c == 101 && set != 0) { set = 0; continue; }
        if (c == 98 && set != 2) {
            if (++i+1 >= codes.size()) return false;
            const int shifted = codes[i];
            if (shifted > 95) return false;
            const int shifted_set = set == 0 ? 1 : 0;
            out.push_back(static_cast<char>(shifted_set == 1 ? shifted+32 : (shifted < 64 ? shifted+32 : shifted-64)));
            continue;
        }
        if (set == 2) {
            if (c > 99) return false;
            out.push_back(static_cast<char>('0'+c/10)); out.push_back(static_cast<char>('0'+c%10));
        } else {
            if (c > 95) return false;
            out.push_back(static_cast<char>(set == 1 ? c+32 : (c < 64 ? c+32 : c-64)));
        }
    }
    return !out.empty();
}

inline bool decode_code128(const Runs& runs, size_t offset, Decoded& out) {
    int start = -1; double start_error = 1e9;
    if (!code128_symbol(runs, offset, 103, 105, start, start_error)) return false;
    int start_width = 0;
    for (int i = 0; i < 6; ++i) start_width += runs.width[offset+static_cast<size_t>(i)];
    const double unit = start_width / 11.0;
    if (!quiet_before(runs, offset, unit, 4)) return false;
    std::vector<int> codes{start};
    double score = start_error;
    size_t pos = offset+6;
    for (int index = 0; index < 130; ++index) {
        if (pos+7 <= runs.width.size() && runs.color[pos] == 1 &&
            error(runs, pos, kCode128[106], 7) < 0.25 &&
            quiet_after(runs, pos+7, unit, 2.5)) {
            if (codes.size() < 3) return false;
            const int check = codes.back();
            codes.pop_back();
            int weighted = codes[0];
            for (size_t k = 1; k < codes.size(); ++k) weighted += codes[k]*static_cast<int>(k);
            if (weighted % 103 != check) return false;
            std::string text;
            codes.push_back(check); // decoder esclude l'ultimo come checksum
            if (!decode_code128_text(codes, text)) return false;
            out = {"code_128", text, runs.start[offset],
                   runs.start[pos+6]+runs.width[pos+6], std::clamp(0.99-score/(codes.size()*3.0),0.3,0.999)};
            return true;
        }
        int c = -1; double e = 1e9;
        if (!code128_symbol(runs, pos, 0, 105, c, e)) return false;
        codes.push_back(c); score += e; pos += 6;
    }
    return false;
}

inline double code39_pattern_error(const Runs& runs, size_t offset, const char* pattern) {
    if (offset+9 > runs.width.size() || runs.color[offset] != 1) return 1e9;
    int total = 0;
    for (int i = 0; i < 9; ++i) total += runs.width[offset+static_cast<size_t>(i)];
    if (total <= 0) return 1e9;
    double delta = 0, worst = 0;
    for (int i = 0; i < 9; ++i) {
        const int expected = pattern[i] == 'w' ? 3 : 1;
        const double d = std::abs(runs.width[offset+static_cast<size_t>(i)]*15.0/total-expected);
        delta += d; worst = std::max(worst,d);
    }
    return worst > 1.3 ? 1e9 : delta/15.0;
}

inline bool code39_symbol(const Runs& runs, size_t offset, char& value, double& score) {
    if (offset+9 > runs.width.size() || runs.color[offset] != 1) return false;
    score = 1e9; value = 0;
    for (const auto& entry : kCode39) {
        const double current = code39_pattern_error(runs,offset,entry.second);
        if (current < score) { score=current; value=entry.first; }
    }
    return value != 0 && score < 0.30;
}

inline bool decode_code39(const Runs& runs, size_t offset, Decoded& out) {
    const double score_start = code39_pattern_error(runs,offset,kCode39.back().second);
    if (score_start >= 0.30) return false;
    double score = score_start;
    int start_width = 0;
    for (int i=0;i<9;++i) start_width += runs.width[offset+static_cast<size_t>(i)];
    const double unit = start_width/15.0;
    if (!quiet_before(runs,offset,unit,4)) return false;
    std::string text;
    size_t pos=offset+9;
    for (int k=0;k<128;++k) {
        if (pos>=runs.width.size() || runs.color[pos]!=0 || runs.width[pos] > unit*2.7)
            return false;
        ++pos;
        char ch=0; double e=1e9;
        if (!code39_symbol(runs,pos,ch,e)) return false;
        score += e;
        if (ch=='*') {
            if (text.empty() || !quiet_after(runs,pos+9,unit,3)) return false;
            out={"code_39",text,runs.start[offset],
                 runs.start[pos+8]+runs.width[pos+8],std::clamp(0.99-score/(text.size()*3.0+2),0.3,0.999)};
            return true;
        }
        text.push_back(ch);
        pos+=9;
    }
    return false;
}

inline Runs make_runs(const std::vector<std::uint8_t>& bits) {
    Runs out;
    if (bits.empty()) return out;
    std::uint8_t color = bits[0]; int count = 1, start = 0;
    for (int i = 1; i < static_cast<int>(bits.size()); ++i) {
        if (bits[static_cast<size_t>(i)] == color) { ++count; continue; }
        out.width.push_back(count); out.color.push_back(color); out.start.push_back(start);
        color = bits[static_cast<size_t>(i)]; count = 1; start = i;
    }
    out.width.push_back(count); out.color.push_back(color); out.start.push_back(start);
    return out;
}

struct Cluster {
    LinearHit hit;
    bool horizontal = true;
    int last_cross = 0, votes = 0;
};

struct KnownRegion {
    int main_from = 0, main_to = 0;
    int cross_from = 0, cross_to = 0;
};

inline bool known_run(const std::vector<KnownRegion>& regions, int main_pos, int cross) {
    for (const auto& region : regions)
        if (main_pos >= region.main_from && main_pos < region.main_to &&
            cross >= region.cross_from && cross <= region.cross_to) return true;
    return false;
}

inline std::pair<int,int> bar_cross_extent(const std::uint8_t* gray, int width, int height,
                                           int stride, bool horizontal, bool reverse,
                                           int along, int cross, int threshold, int margin) {
    const int length = horizontal ? width : height;
    const int cross_length = horizontal ? height : width;
    const int main = reverse ? length-1-along : along;
    const auto black = [&](int c) {
        return horizontal ? gray[static_cast<size_t>(c)*stride+main] < threshold
                          : gray[static_cast<size_t>(main)*stride+c] < threshold;
    };
    int first = cross, last = cross;
    while (first > 0 && black(first-1)) --first;
    while (last+1 < cross_length && black(last+1)) ++last;
    return {std::max(0,first-margin),std::min(cross_length-1,last+margin)};
}

inline void add_cluster(std::vector<Cluster>& clusters, const LinearHit& candidate,
                        bool horizontal, int cross, int step) {
    for (auto& cluster : clusters) {
        if (cluster.horizontal != horizontal || cluster.hit.format != candidate.format ||
            cluster.hit.text != candidate.text || cross-cluster.last_cross > step*3) continue;
        const double a0 = horizontal ? cluster.hit.x : cluster.hit.y;
        const double a1 = a0 + (horizontal ? cluster.hit.w : cluster.hit.h);
        const double b0 = horizontal ? candidate.x : candidate.y;
        const double b1 = b0 + (horizontal ? candidate.w : candidate.h);
        const double overlap = std::max(0.0, std::min(a1,b1)-std::max(a0,b0));
        const double shorter = std::min(a1-a0,b1-b0);
        if (shorter <= 0 || overlap/shorter < 0.60) continue;
        const double x0 = std::min(cluster.hit.x, candidate.x);
        const double y0 = std::min(cluster.hit.y, candidate.y);
        const double x1 = std::max(cluster.hit.x+cluster.hit.w, candidate.x+candidate.w);
        const double y1 = std::max(cluster.hit.y+cluster.hit.h, candidate.y+candidate.h);
        cluster.hit.x=x0; cluster.hit.y=y0; cluster.hit.w=x1-x0; cluster.hit.h=y1-y0;
        cluster.hit.confidence = std::max(cluster.hit.confidence, candidate.confidence);
        cluster.last_cross = cross; ++cluster.votes;
        return;
    }
    if (clusters.size() < 128) clusters.push_back({candidate,horizontal,cross,1});
}

// Test-only: check the real start guard of each supported family before a
// complete raw decode. A narrow bar may disappear in the smoothed scanline.
inline bool scan_raw_line(const std::vector<std::uint8_t>& bits,
                          const std::uint8_t* gray, int width, int height, int stride,
                          bool horizontal, bool reverse, int cross, int threshold,
                          int step, int raw_xor, std::vector<Cluster>& clusters,
                          std::vector<KnownRegion>& known_regions, bool first_only) {
    const int length = horizontal ? width : height;
    const Runs runs = make_runs(bits);
    bool found_first = false;
    for (size_t i = 0; i < runs.width.size() && !found_first; ++i) {
        if (runs.color[i] != 1) continue;
        const int start_main = reverse ? length-1-runs.start[i] : runs.start[i];
        if (known_run(known_regions,start_main,cross)) continue;
        const double guard = guard_error(runs,i,3);
        const double ean_unit = i+3 <= runs.width.size() ?
            (runs.width[i]+runs.width[i+1]+runs.width[i+2])/3.0 : 0.0;
        const bool ean_start = guard <= 0.42 &&
            quiet_before(runs,i,ean_unit,3);
        int start_code = -1; double start_error = 1e9;
        const bool code128_start = code128_symbol(runs,i,103,105,start_code,start_error) &&
            quiet_before(runs,i,(runs.width[i]+runs.width[i+1]+runs.width[i+2]+
                                 runs.width[i+3]+runs.width[i+4]+runs.width[i+5])/11.0,4);
        const bool code39_pattern = code39_pattern_error(runs,i,kCode39.back().second) < 0.30;
        int code39_width = 0;
        if (code39_pattern) for (int j=0;j<9;++j) code39_width += runs.width[i+j];
        const bool code39_start = code39_pattern &&
            quiet_before(runs,i,code39_width/15.0,4);
        if (!ean_start && !code128_start && !code39_start) continue;
        Decoded d;
        bool valid = false;
        if (ean_start) {
            if (raw_xor >= 58) valid = decode_ean13(runs,i,d);
            if (!valid && raw_xor >= 42) valid = decode_ean8(runs,i,d);
            if (!valid && raw_xor >= 32) valid = decode_upce(runs,i,d);
        }
        if (!valid && code128_start) valid = decode_code128(runs,i,d);
        if (!valid && code39_start) valid = decode_code39(runs,i,d);
        if (!valid) continue;
        const int from = reverse ? length-d.to : d.from;
        const int to = reverse ? length-d.from : d.to;
        const int bar_along = runs.start[i]+std::max(0,runs.width[i]/2);
        const auto extent = bar_cross_extent(gray,width,height,stride,horizontal,reverse,
                                              bar_along,cross,threshold,2);
        LinearHit hit;
        hit.format=std::move(d.format); hit.text=std::move(d.text); hit.confidence=d.confidence;
        if (horizontal) { hit.x=from; hit.y=extent.first; hit.w=to-from; hit.h=extent.second-extent.first+1; }
        else { hit.x=extent.first; hit.y=from; hit.w=extent.second-extent.first+1; hit.h=to-from; }
        add_cluster(clusters,hit,horizontal,cross,step);
        known_regions.push_back({from,to,extent.first,extent.second});
        found_first = first_only;
    }
    return found_first;
}

inline bool scan_axis(const std::uint8_t* gray, int width, int height, int stride,
                      bool horizontal, bool reverse, std::vector<Cluster>& clusters,
                      std::vector<KnownRegion>& known_regions, bool first_only = false) {
    const int length = horizontal ? width : height;
    const int cross_length = horizontal ? height : width;
    if (length < 40 || cross_length < 4) return false;
    const int step = std::max(2, cross_length / 90);
    std::vector<std::uint8_t> raw(static_cast<size_t>(length)), bits(static_cast<size_t>(length)),
                              smooth(static_cast<size_t>(length));
    std::vector<int> all_edges(static_cast<size_t>(length)+1), strong_edges(static_cast<size_t>(length)+1);
    bool found_first = false;
    for (int cross = std::min(step/2, cross_length-1); cross < cross_length && !found_first; cross += step) {
        std::uint8_t low = 255, high = 0;
        for (int p = 0; p < length; ++p) {
            const int a = reverse ? length-1-p : p;
            const std::uint8_t pixel = horizontal ? gray[static_cast<size_t>(cross)*stride+a]
                                                   : gray[static_cast<size_t>(a)*stride+cross];
            low = std::min(low,pixel); high = std::max(high,pixel);
            raw[static_cast<size_t>(p)] = pixel;
        }
        // Maschera le regioni gia' decodificate: le transizioni XOR residue
        // rappresentano solo altri simboli ancora da cercare sulla stessa riga.
        for (const auto& region : known_regions) {
            if (cross < region.cross_from || cross > region.cross_to) continue;
            const int first = std::clamp(reverse ? length-region.main_to : region.main_from,0,length);
            const int last = std::clamp(reverse ? length-region.main_from : region.main_to,0,length);
            if (first >= last) continue;
            const std::uint8_t fill = raw[static_cast<size_t>(first > 0 ? first-1 :
                                                              (last < length ? last : first))];
            std::fill(raw.begin()+first,raw.begin()+last,fill);
        }
        low=255; high=0;
        for (const auto pixel: raw) { low=std::min(low,pixel); high=std::max(high,pixel); }
        const int contrast = static_cast<int>(high)-low;
        if (contrast < 16) continue;
        const int threshold = low + (high-low)/2;
        const int strong_delta = std::max(7,contrast/6);
        int raw_xor = 0, raw_strong = 0;
        for (int p=1;p<length;++p) {
            const auto curr=raw[static_cast<size_t>(p)], prev=raw[static_cast<size_t>(p-1)];
            const int edge=(curr<threshold) ^ (prev<threshold);
            raw_xor += edge;
            raw_strong += edge && std::abs(static_cast<int>(curr)-prev)>=strong_delta;
        }
        if ((contrast < 40 && raw_strong < 8) ||
            (contrast >= 40 && raw_strong < 12 && raw_xor < 20)) continue;
        for (int p = 0; p < length; ++p)
            bits[static_cast<size_t>(p)] = raw[static_cast<size_t>(p)] < threshold ? 1 : 0;
        smooth = bits;
        for (int p = 1; p+1 < length; ++p)
            if (bits[static_cast<size_t>(p-1)] == bits[static_cast<size_t>(p+1)] &&
                bits[static_cast<size_t>(p)] != bits[static_cast<size_t>(p-1)])
                smooth[static_cast<size_t>(p)] = bits[static_cast<size_t>(p-1)];
        all_edges[0] = 0; strong_edges[0] = 0;
        for (int p = 1; p < length; ++p) {
            const auto curr = raw[static_cast<size_t>(p)];
            const auto prev = raw[static_cast<size_t>(p-1)];
            const int edge = smooth[static_cast<size_t>(p)] ^ smooth[static_cast<size_t>(p-1)];
            all_edges[static_cast<size_t>(p+1)] = all_edges[static_cast<size_t>(p)] + edge;
            strong_edges[static_cast<size_t>(p+1)] = strong_edges[static_cast<size_t>(p)] +
                (edge && std::abs(static_cast<int>(curr)-prev) >= strong_delta);
        }
        const int removed_edges = raw_xor - all_edges[static_cast<size_t>(length)];
        const bool raw_candidate = !found_first && raw_xor >= 24 && raw_strong >= 20 &&
            removed_edges >= 6;
        if (strong_edges[static_cast<size_t>(length)] < 12 && all_edges[static_cast<size_t>(length)] < 20) {
            if (raw_candidate)
                found_first = scan_raw_line(bits,gray,width,height,stride,horizontal,reverse,
                                            cross,threshold,step,raw_xor,clusters,known_regions,first_only);
            continue;
        }
        const Runs runs = make_runs(smooth);
        for (size_t i = 0; i < runs.width.size() && !found_first; ++i) {
            if (runs.color[i] != 1) continue;
            const int start_main = reverse ? length-1-runs.start[i] : runs.start[i];
            if (known_run(known_regions,start_main,cross)) continue;
            const int start = runs.start[i];
            const int end = std::min(length,start+std::max(128,std::min(320,runs.width[i]*50)));
            if (strong_edges[static_cast<size_t>(end)]-strong_edges[static_cast<size_t>(start)] < 12 &&
                all_edges[static_cast<size_t>(end)]-all_edges[static_cast<size_t>(start)] < 20) continue;
            for (int kind = 0; kind < 5; ++kind) {
                Decoded d;
                const bool valid = kind == 0 ? decode_ean13(runs,i,d) :
                                   kind == 1 ? decode_ean8(runs,i,d) :
                                   kind == 2 ? decode_upce(runs,i,d) :
                                   kind == 3 ? decode_code128(runs,i,d) : decode_code39(runs,i,d);
                if (!valid) continue;
                const int from = reverse ? length-d.to : d.from;
                const int to = reverse ? length-d.from : d.to;
                const int bar_along = runs.start[i]+std::max(0,runs.width[i]/2);
                const auto extent = bar_cross_extent(gray,width,height,stride,horizontal,reverse,
                                                      bar_along,cross,threshold,2);
                LinearHit hit;
                hit.format=std::move(d.format); hit.text=std::move(d.text); hit.confidence=d.confidence;
                if (horizontal) { hit.x=from; hit.y=extent.first; hit.w=to-from; hit.h=extent.second-extent.first+1; }
                else { hit.x=extent.first; hit.y=from; hit.w=extent.second-extent.first+1; hit.h=to-from; }
                add_cluster(clusters,hit,horizontal,cross,step);
                known_regions.push_back({from,to,extent.first,extent.second});
                found_first = first_only;
                break;
            }
        }
        if (raw_candidate && !found_first)
            found_first = scan_raw_line(bits,gray,width,height,stride,horizontal,reverse,
                                        cross,threshold,step,raw_xor,clusters,known_regions,first_only);
    }
    for (auto& cluster : clusters) {
        if (cluster.horizontal != horizontal) continue;
        if (horizontal) {
            const double y0 = std::max(0.0,cluster.hit.y-step);
            const double y1 = std::min(static_cast<double>(height),cluster.hit.y+cluster.hit.h+step);
            cluster.hit.y=y0; cluster.hit.h=std::max(1.0,y1-y0);
        } else {
            const double x0 = std::max(0.0,cluster.hit.x-step);
            const double x1 = std::min(static_cast<double>(width),cluster.hit.x+cluster.hit.w+step);
            cluster.hit.x=x0; cluster.hit.w=std::max(1.0,x1-x0);
        }
    }
    return found_first;
}

} // namespace linear_detail

// Test necessario per il fast path EAN-13/UPC-A del vecchio decoder.
// Ogni simbolo valido contiene almeno 59 run (58 transizioni) in una delle
// tre righe lette; l'isolamento di pixel nel decoder puo' solo togliere
// transizioni, non crearne. Se questo predicato e' falso, tentare quel
// decoder non puo' produrre un codice. Nessuna allocazione o matrice copiata.
inline bool possible_ean_on_fast_rows(const std::uint8_t* gray, int width, int height, int stride) {
    if (!gray || width <= 32 || height <= 16 || stride < width) return false;
    for (double ratio : {0.34, 0.50, 0.66}) {
        const int y = std::clamp(static_cast<int>(std::round(height * ratio)), 0, height-1);
        const auto* row = gray + static_cast<size_t>(y) * stride;
        std::uint8_t low = 255, high = 0;
        for (int x = 0; x < width; ++x) {
            low = std::min(low, row[x]);
            high = std::max(high, row[x]);
        }
        const int spread = static_cast<int>(high) - low;
        if (spread < 24) continue;
        const int threshold = low + spread/2;
        int transitions = 0;
        bool previous = row[0] < threshold;
        for (int x = 1; x < width; ++x) {
            const bool black = row[x] < threshold;
            transitions += black != previous;
            if (transitions >= 58) return true;
            previous = black;
        }
    }
    return false;
}

// Certificato negativo per il lettore lineare. Ripete SOLO i predicati
// necessari a entrare nel decoder di scan_axis sulle stesse scanline. Le
// scansioni inverse hanno identici min/max, threshold e conteggi, quindi
// bastano una lettura orizzontale e una verticale. Se tutte le linee falliscono
// qui, scan_axis non può chiamare alcun decoder né creare known_regions.
// Tenere queste soglie sincronizzate con scan_axis quando cambia il gate.
inline bool may_have_linear_code(const std::uint8_t* gray, int width, int height,
                                 int stride) {
    if (!gray || width <= 0 || height <= 0 || stride < width) return false;
    const auto axis = [&](bool horizontal) {
        const int length = horizontal ? width : height;
        const int cross_length = horizontal ? height : width;
        if (length < 40 || cross_length < 4) return false;
        const int step = std::max(2, cross_length / 90);
        for (int cross = std::min(step/2, cross_length-1); cross < cross_length; cross += step) {
            std::uint8_t low = 255, high = 0;
            int raw_possible = 9999;
            if (horizontal) {
                const auto* row = gray + static_cast<std::size_t>(cross) * stride;
#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
                const __m128i zero = _mm_setzero_si128();
                const __m128i six = _mm_set1_epi8(6);
                __m128i minv = _mm_set1_epi8(static_cast<char>(0xff));
                __m128i maxv = zero;
                raw_possible = 0;
                low = high = row[0];
                int p = 1;
                for (; p + 15 < length; p += 16) {
                    const auto pixels = _mm_loadu_si128(reinterpret_cast<const __m128i*>(row+p));
                    const auto prior = _mm_loadu_si128(reinterpret_cast<const __m128i*>(row+p-1));
                    minv = _mm_min_epu8(minv,pixels);
                    maxv = _mm_max_epu8(maxv,pixels);
                    const auto diff = _mm_or_si128(_mm_subs_epu8(pixels,prior),
                                                   _mm_subs_epu8(prior,pixels));
                    const auto positive = _mm_subs_epu8(diff,six);
                    unsigned active = static_cast<unsigned>(~_mm_movemask_epi8(
                        _mm_cmpeq_epi8(positive,zero))) & 0xffffu;
                    active = active - ((active >> 1) & 0x5555u);
                    active = (active & 0x3333u) + ((active >> 2) & 0x3333u);
                    active = (active + (active >> 4)) & 0x0f0fu;
                    active += active >> 8;
                    raw_possible += static_cast<int>(active & 0x1fu);
                }
                alignas(16) std::uint8_t mins[16], maxes[16];
                _mm_store_si128(reinterpret_cast<__m128i*>(mins),minv);
                _mm_store_si128(reinterpret_cast<__m128i*>(maxes),maxv);
                for (int i = 0; i < 16; ++i) {
                    low = std::min(low,mins[i]); high = std::max(high,maxes[i]);
                }
                for (; p < length; ++p) {
                    low = std::min(low,row[p]); high = std::max(high,row[p]);
                    raw_possible += std::abs(static_cast<int>(row[p])-row[p-1]) >= 7;
                }
#else
                for (int p = 0; p < length; ++p) {
                    low = std::min(low,row[p]); high = std::max(high,row[p]);
                }
#endif
            } else {
                for (int p = 0; p < length; ++p) {
                    const auto value = gray[static_cast<std::size_t>(p) * stride + cross];
                    low = std::min(low,value); high = std::max(high,value);
                }
            }
            const int contrast = static_cast<int>(high) - low;
            if (contrast < 16) continue;
            if (horizontal && contrast < 40 && raw_possible < 8) continue;
            const int threshold = low + contrast/2;
            const int strong_delta = std::max(7,contrast/6);
            int raw_xor = 0, raw_strong = 0;
            std::uint8_t previous = horizontal
                ? gray[static_cast<std::size_t>(cross) * stride]
                : gray[cross];
            for (int p = 1; p < length; ++p) {
                const auto current = horizontal
                    ? gray[static_cast<std::size_t>(cross) * stride + p]
                    : gray[static_cast<std::size_t>(p) * stride + cross];
                const bool edge = (current < threshold) != (previous < threshold);
                raw_xor += edge;
                raw_strong += edge && std::abs(static_cast<int>(current)-previous) >= strong_delta;
                previous = current;
                if (contrast < 40 ? raw_strong >= 8 : (raw_strong >= 12 || raw_xor >= 20))
                    return true;
            }
        }
        return false;
    };
    return axis(true) || axis(false);
}

// Predizione dell'asse per la lettura singola. Usa una piccola matrice di
// proiezioni (5 righe e 5 colonne) dei bordi XOR ad alto contrasto; non
// esclude mai l'altro asse, ne cambia soltanto la priorita'.
inline int axis_edge_score(const std::uint8_t* gray, int width, int height, int stride,
                           bool horizontal, int cross) {
    const int length = horizontal ? width : height;
    const auto pixel = [&](int p) {
        return horizontal ? gray[static_cast<size_t>(cross)*stride+p]
                          : gray[static_cast<size_t>(p)*stride+cross];
    };
    std::uint8_t low = 255, high = 0;
    for (int p = 0; p < length; ++p) {
        const auto value = pixel(p);
        low = std::min(low,value); high = std::max(high,value);
    }
    const int contrast = static_cast<int>(high)-low;
    if (contrast < 16) return 0;
    const int threshold = low + contrast/2;
    const int delta = std::max(7,contrast/6);
    int edges = 0;
    auto prior = pixel(0);
    bool prior_black = prior < threshold;
    for (int p = 1; p < length; ++p) {
        const auto value = pixel(p);
        const bool black = value < threshold;
        edges += (black != prior_black) && std::abs(static_cast<int>(value)-prior) >= delta;
        prior = value; prior_black = black;
    }
    return edges;
}

inline bool predict_vertical_first(const std::uint8_t* gray, int width, int height, int stride) {
    if (!gray || width < 40 || height < 40 || stride < width) return false;
    int horizontal_score = 0;
    for (int i = 1; i <= 5; ++i) {
        const int row = std::min(height-1, i*height/6);
        horizontal_score = std::max(horizontal_score,
            axis_edge_score(gray,width,height,stride,true,row));
    }
    if (horizontal_score >= 32) return false;
    int vertical_score = 0;
    for (int i = 1; i <= 5; ++i) {
        const int column = std::min(width-1, i*width/6);
        vertical_score = std::max(vertical_score,
            axis_edge_score(gray,width,height,stride,false,column));
    }
    return vertical_score >= 12 && vertical_score >= horizontal_score*3;
}

inline std::vector<LinearHit> scan_linear(const std::uint8_t* gray, int width, int height,
                                          int stride, unsigned max_codes) {
    std::vector<LinearHit> out;
    if (!gray || width <= 0 || height <= 0 || stride < width || max_codes == 0) return out;
    std::vector<linear_detail::Cluster> clusters;
    std::vector<linear_detail::KnownRegion> horizontal_regions, vertical_regions;
    const bool first_only = max_codes == 1;
    const bool vertical_first = first_only && predict_vertical_first(gray,width,height,stride);
    bool found = false;
    if (vertical_first) {
        found = linear_detail::scan_axis(gray,width,height,stride,false,false,clusters,vertical_regions,true);
        if (!found) found = linear_detail::scan_axis(gray,width,height,stride,false,true,clusters,vertical_regions,true);
        if (!found) found = linear_detail::scan_axis(gray,width,height,stride,true,false,clusters,horizontal_regions,true);
        if (!found) linear_detail::scan_axis(gray,width,height,stride,true,true,clusters,horizontal_regions,true);
    } else {
        found = linear_detail::scan_axis(gray,width,height,stride,true,false,clusters,horizontal_regions,first_only);
        if (!found) found = linear_detail::scan_axis(gray,width,height,stride,true,true,clusters,horizontal_regions,first_only);
        if (!found) found = linear_detail::scan_axis(gray,width,height,stride,false,false,clusters,vertical_regions,first_only);
        if (!found) linear_detail::scan_axis(gray,width,height,stride,false,true,clusters,vertical_regions,first_only);
    }
    std::sort(clusters.begin(),clusters.end(),[](const auto& a, const auto& b) {
        if (a.votes != b.votes) return a.votes > b.votes;
        return a.hit.confidence > b.hit.confidence;
    });
    for (const auto& cluster : clusters) {
        if (cluster.hit.w <= 0 || cluster.hit.h <= 0) continue;
        bool duplicate = false;
        for (const auto& prior : out) {
            if (prior.format != cluster.hit.format || prior.text != cluster.hit.text) continue;
            const double ix = std::max(0.0,std::min(prior.x+prior.w,cluster.hit.x+cluster.hit.w)-
                                           std::max(prior.x,cluster.hit.x));
            const double iy = std::max(0.0,std::min(prior.y+prior.h,cluster.hit.y+cluster.hit.h)-
                                           std::max(prior.y,cluster.hit.y));
            const double small = std::min(prior.w*prior.h,cluster.hit.w*cluster.hit.h);
            if (small > 0 && ix*iy/small > 0.45) { duplicate=true; break; }
        }
        if (!duplicate) out.push_back(cluster.hit);
        if (out.size() >= max_codes) break;
    }
    return out;
}

} // namespace miraOCR::detail

