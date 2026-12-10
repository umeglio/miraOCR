#include "miraOCR.hpp"
// Modulo interno originale: linear_native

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


// Modulo interno originale: linear_photo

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

// Modulo interno originale: qr_negative_bound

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

// Modulo interno originale: qr_detect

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

// Modulo interno originale: qr_decode

// QR Model 2: lettura dei moduli, correzione Reed-Solomon e payload.
// Implementazione originale per miraOCR, senza librerie di terze parti.

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace miraOCR::detail {

struct QrPayload { std::string text; };

namespace qr {

struct Blocks { int ecc, group1, data1, group2, data2; };
// Parametri numerici della struttura dei blocchi definiti da ISO/IEC 18004.
// Colonne per livello di correzione L, M, Q, H. Versioni 1..40.
constexpr std::array<std::array<Blocks, 4>, 41> kBlocks = {{
    {{{0,0,0,0,0},{0,0,0,0,0},{0,0,0,0,0},{0,0,0,0,0}}},
    {{{7,1,19,0,0},{10,1,16,0,0},{13,1,13,0,0},{17,1,9,0,0}}}, // v1
    {{{10,1,34,0,0},{16,1,28,0,0},{22,1,22,0,0},{28,1,16,0,0}}}, // v2
    {{{15,1,55,0,0},{26,1,44,0,0},{18,2,17,0,0},{22,2,13,0,0}}}, // v3
    {{{20,1,80,0,0},{18,2,32,0,0},{26,2,24,0,0},{16,4,9,0,0}}}, // v4
    {{{26,1,108,0,0},{24,2,43,0,0},{18,2,15,2,16},{22,2,11,2,12}}}, // v5
    {{{18,2,68,0,0},{16,4,27,0,0},{24,4,19,0,0},{28,4,15,0,0}}}, // v6
    {{{20,2,78,0,0},{18,4,31,0,0},{18,2,14,4,15},{26,4,13,1,14}}}, // v7
    {{{24,2,97,0,0},{22,2,38,2,39},{22,4,18,2,19},{26,4,14,2,15}}}, // v8
    {{{30,2,116,0,0},{22,3,36,2,37},{20,4,16,4,17},{24,4,12,4,13}}}, // v9
    {{{18,2,68,2,69},{26,4,43,1,44},{24,6,19,2,20},{28,6,15,2,16}}}, // v10
    {{{20,4,81,0,0},{30,1,50,4,51},{28,4,22,4,23},{24,3,12,8,13}}}, // v11
    {{{24,2,92,2,93},{22,6,36,2,37},{26,4,20,6,21},{28,7,14,4,15}}}, // v12
    {{{26,4,107,0,0},{22,8,37,1,38},{24,8,20,4,21},{22,12,11,4,12}}}, // v13
    {{{30,3,115,1,116},{24,4,40,5,41},{20,11,16,5,17},{24,11,12,5,13}}}, // v14
    {{{22,5,87,1,88},{24,5,41,5,42},{30,5,24,7,25},{24,11,12,7,13}}}, // v15
    {{{24,5,98,1,99},{28,7,45,3,46},{24,15,19,2,20},{30,3,15,13,16}}}, // v16
    {{{28,1,107,5,108},{28,10,46,1,47},{28,1,22,15,23},{28,2,14,17,15}}}, // v17
    {{{30,5,120,1,121},{26,9,43,4,44},{28,17,22,1,23},{28,2,14,19,15}}}, // v18
    {{{28,3,113,4,114},{26,3,44,11,45},{26,17,21,4,22},{26,9,13,16,14}}}, // v19
    {{{28,3,107,5,108},{26,3,41,13,42},{30,15,24,5,25},{28,15,15,10,16}}}, // v20
    {{{28,4,116,4,117},{26,17,42,0,0},{28,17,22,6,23},{30,19,16,6,17}}}, // v21
    {{{28,2,111,7,112},{28,17,46,0,0},{30,7,24,16,25},{24,34,13,0,0}}}, // v22
    {{{30,4,121,5,122},{28,4,47,14,48},{30,11,24,14,25},{30,16,15,14,16}}}, // v23
    {{{30,6,117,4,118},{28,6,45,14,46},{30,11,24,16,25},{30,30,16,2,17}}}, // v24
    {{{26,8,106,4,107},{28,8,47,13,48},{30,7,24,22,25},{30,22,15,13,16}}}, // v25
    {{{28,10,114,2,115},{28,19,46,4,47},{28,28,22,6,23},{30,33,16,4,17}}}, // v26
    {{{30,8,122,4,123},{28,22,45,3,46},{30,8,23,26,24},{30,12,15,28,16}}}, // v27
    {{{30,3,117,10,118},{28,3,45,23,46},{30,4,24,31,25},{30,11,15,31,16}}}, // v28
    {{{30,7,116,7,117},{28,21,45,7,46},{30,1,23,37,24},{30,19,15,26,16}}}, // v29
    {{{30,5,115,10,116},{28,19,47,10,48},{30,15,24,25,25},{30,23,15,25,16}}}, // v30
    {{{30,13,115,3,116},{28,2,46,29,47},{30,42,24,1,25},{30,23,15,28,16}}}, // v31
    {{{30,17,115,0,0},{28,10,46,23,47},{30,10,24,35,25},{30,19,15,35,16}}}, // v32
    {{{30,17,115,1,116},{28,14,46,21,47},{30,29,24,19,25},{30,11,15,46,16}}}, // v33
    {{{30,13,115,6,116},{28,14,46,23,47},{30,44,24,7,25},{30,59,16,1,17}}}, // v34
    {{{30,12,121,7,122},{28,12,47,26,48},{30,39,24,14,25},{30,22,15,41,16}}}, // v35
    {{{30,6,121,14,122},{28,6,47,34,48},{30,46,24,10,25},{30,2,15,64,16}}}, // v36
    {{{30,17,122,4,123},{28,29,46,14,47},{30,49,24,10,25},{30,24,15,46,16}}}, // v37
    {{{30,4,122,18,123},{28,13,46,32,47},{30,48,24,14,25},{30,42,15,32,16}}}, // v38
    {{{30,20,117,4,118},{28,40,47,7,48},{30,43,24,22,25},{30,10,15,67,16}}}, // v39
    {{{30,19,118,6,119},{28,18,47,31,48},{30,34,24,34,25},{30,20,15,61,16}}}, // v40
}};

inline std::uint8_t at(const std::vector<std::uint8_t>& image, int side, int row, int col) {
    return image[static_cast<size_t>(row) * side + col] & 1u;
}

inline int hamming(int a, int b) {
    unsigned difference = static_cast<unsigned>(a ^ b);
    int count = 0;
    while (difference) { difference &= difference - 1; ++count; }
    return count;
}

inline int format_code(int data) {
    int bits = data << 10;
    for (int i = 14; i >= 10; --i)
        if ((bits >> i) & 1) bits ^= 0x537 << (i - 10);
    return ((data << 10) | bits) ^ 0x5412;
}

inline int version_code(int version) {
    int bits = version << 12;
    for (int i = 17; i >= 12; --i)
        if ((bits >> i) & 1) bits ^= 0x1f25 << (i - 12);
    return (version << 12) | bits;
}

inline int read_format_a(const std::vector<std::uint8_t>& image, int side) {
    int bits = 0;
    for (int i = 0; i <= 5; ++i) bits |= at(image, side, i, 8) << i;
    bits |= at(image, side, 7, 8) << 6;
    bits |= at(image, side, 8, 8) << 7;
    bits |= at(image, side, 8, 7) << 8;
    for (int i = 9; i < 15; ++i) bits |= at(image, side, 8, 14 - i) << i;
    return bits;
}

inline int read_format_b(const std::vector<std::uint8_t>& image, int side) {
    int bits = 0;
    for (int i = 0; i < 8; ++i) bits |= at(image, side, 8, side - 1 - i) << i;
    for (int i = 8; i < 15; ++i) bits |= at(image, side, side - 15 + i, 8) << i;
    return bits;
}

inline bool version_ok(const std::vector<std::uint8_t>& image, int side, int version) {
    if (version < 7) return true;
    int a = 0, b = 0;
    for (int i = 0; i < 18; ++i) {
        a |= at(image, side, i / 3, side - 11 + i % 3) << i;
        b |= at(image, side, side - 11 + i % 3, i / 3) << i;
    }
    const int expected = version_code(version);
    return std::min(hamming(a, expected), hamming(b, expected)) <= 3;
}

inline bool finder_ok(const std::vector<std::uint8_t>& image, int side) {
    const std::array<std::pair<int,int>,3> origins = {{{0,0},{0,side-7},{side-7,0}}};
    for (auto [base_row, base_col] : origins) {
        int errors = 0;
        for (int r = 0; r < 7; ++r) for (int c = 0; c < 7; ++c) {
            const bool dark = r == 0 || r == 6 || c == 0 || c == 6 ||
                              (r >= 2 && r <= 4 && c >= 2 && c <= 4);
            if (at(image, side, base_row+r, base_col+c) != dark) ++errors;
        }
        if (errors > 4) return false;
    }
    return true;
}

inline std::vector<int> alignment_centers(int version, int side) {
    if (version == 1) return {};
    const int count = version / 7 + 2;
    const int nominal_step = (side - 13 + count - 2) / (count - 1);
    const int even_step = version == 32 ? 26 : (nominal_step + 1) & ~1;
    std::vector<int> centers{6};
    for (int i = count - 2; i >= 0; --i) centers.push_back(side - 7 - i * even_step);
    return centers;
}

inline std::vector<std::uint8_t> reserved_map(int side, int version) {
    std::vector<std::uint8_t> map(static_cast<size_t>(side) * side, 0);
    auto mark = [&](int row, int col) {
        if (row >= 0 && col >= 0 && row < side && col < side)
            map[static_cast<size_t>(row) * side + col] = 1;
    };
    for (int r = 0; r <= 8; ++r) for (int c = 0; c <= 8; ++c) mark(r,c);
    for (int r = 0; r <= 8; ++r) for (int c = 0; c <= 7; ++c) mark(r,side-1-c);
    for (int r = 0; r <= 7; ++r) for (int c = 0; c <= 8; ++c) mark(side-1-r,c);
    for (int i = 0; i < side; ++i) { mark(6,i); mark(i,6); }
    const auto centers = alignment_centers(version, side);
    for (int row : centers) for (int col : centers) {
        if ((row == 6 && col == 6) || (row == 6 && col == side-7) ||
            (row == side-7 && col == 6)) continue;
        for (int dy = -2; dy <= 2; ++dy)
            for (int dx = -2; dx <= 2; ++dx) mark(row+dy, col+dx);
    }
    if (version >= 7) {
        for (int i = 0; i < 18; ++i) {
            mark(i/3, side-11+i%3);
            mark(side-11+i%3, i/3);
        }
    }
    mark(side-8,8);
    return map;
}

inline bool mask_applies(int pattern, int row, int col) {
    const int product = row * col;
    switch (pattern) {
    case 0: return (row + col) % 2 == 0;
    case 1: return row % 2 == 0;
    case 2: return col % 3 == 0;
    case 3: return (row + col) % 3 == 0;
    case 4: return (row/2 + col/3) % 2 == 0;
    case 5: return product % 2 + product % 3 == 0;
    case 6: return (product % 2 + product % 3) % 2 == 0;
    case 7: return ((row + col) % 2 + product % 3) % 2 == 0;
    default: return false;
    }
}

inline std::vector<std::uint8_t> read_codewords(const std::vector<std::uint8_t>& image,
                                                  int side, int version, int mask,
                                                  int expected_bytes) {
    const auto reserved = reserved_map(side, version);
    std::vector<std::uint8_t> bits;
    bits.reserve(static_cast<size_t>(expected_bytes) * 8 + 8);
    bool upward = true;
    for (int right = side - 1; right >= 1; right -= 2) {
        if (right == 6) --right;
        for (int step = 0; step < side; ++step) {
            const int row = upward ? side - 1 - step : step;
            for (int dx = 0; dx < 2; ++dx) {
                const int col = right - dx;
                if (reserved[static_cast<size_t>(row) * side + col]) continue;
                bits.push_back(at(image, side, row, col) ^ mask_applies(mask, row, col));
            }
        }
        upward = !upward;
    }
    if (bits.size() < static_cast<size_t>(expected_bytes) * 8) return {};
    std::vector<std::uint8_t> bytes(static_cast<size_t>(expected_bytes), 0);
    for (int i = 0; i < expected_bytes * 8; ++i)
        bytes[static_cast<size_t>(i/8)] |= bits[static_cast<size_t>(i)] << (7 - i%8);
    return bytes;
}

struct Galois {
    std::array<std::uint8_t, 512> exp{};
    std::array<std::uint8_t, 256> log{};
    std::array<std::uint8_t, 65536> product{};

    Galois() {
        int value = 1;
        for (int i = 0; i < 255; ++i) {
            exp[static_cast<size_t>(i)] = static_cast<std::uint8_t>(value);
            log[static_cast<size_t>(value)] = static_cast<std::uint8_t>(i);
            value <<= 1;
            if (value & 0x100) value ^= 0x11d;
        }
        for (int i = 255; i < 512; ++i) exp[static_cast<size_t>(i)] = exp[static_cast<size_t>(i-255)];
        for (int a = 1; a < 256; ++a)
            for (int b = 1; b < 256; ++b)
                product[static_cast<size_t>(a*256+b)] = exp[static_cast<size_t>(log[a]+log[b])];
    }

    std::uint8_t mul(std::uint8_t a, std::uint8_t b) const {
        return product[static_cast<size_t>(a)*256+b];
    }
    std::uint8_t div(std::uint8_t a, std::uint8_t b) const {
        if (!b) return 0;
        return a ? exp[static_cast<size_t>((255 + log[a] - log[b]) % 255)] : 0;
    }
    std::uint8_t alpha(int exponent) const {
        exponent %= 255;
        return exp[static_cast<size_t>(exponent < 0 ? exponent + 255 : exponent)];
    }
};

inline const Galois& gf() {
    static const Galois instance;
    return instance;
}

inline std::vector<std::uint8_t> syndromes(const std::vector<std::uint8_t>& word, int ecc) {
    std::vector<std::uint8_t> result(static_cast<size_t>(ecc), 0);
    const auto& g = gf();
    for (int root = 0; root < ecc; ++root) {
        std::uint8_t sum = 0;
        const auto x = g.alpha(root);
        for (auto byte : word) sum = g.mul(sum, x) ^ byte;
        result[static_cast<size_t>(root)] = sum;
    }
    return result;
}

inline bool correct_block(std::vector<std::uint8_t>& word, int ecc) {
    const auto& g = gf();
    const auto s = syndromes(word, ecc);
    if (std::all_of(s.begin(), s.end(), [](auto x) { return x == 0; })) return true;
    std::vector<std::uint8_t> locator(static_cast<size_t>(ecc+1), 0);
    std::vector<std::uint8_t> previous(static_cast<size_t>(ecc+1), 0);
    locator[0] = previous[0] = 1;
    int degree = 0, shift = 1;
    std::uint8_t last_discrepancy = 1;
    for (int step = 0; step < ecc; ++step) {
        std::uint8_t delta = s[static_cast<size_t>(step)];
        for (int i = 1; i <= degree; ++i)
            delta ^= g.mul(locator[static_cast<size_t>(i)], s[static_cast<size_t>(step-i)]);
        if (!delta) { ++shift; continue; }
        const auto saved = locator;
        const auto scale = g.div(delta, last_discrepancy);
        for (int i = 0; i + shift <= ecc; ++i)
            locator[static_cast<size_t>(i+shift)] ^= g.mul(scale, previous[static_cast<size_t>(i)]);
        if (2 * degree <= step) {
            degree = step + 1 - degree;
            previous = saved;
            last_discrepancy = delta;
            shift = 1;
        } else ++shift;
    }
    if (degree <= 0 || degree > ecc/2 || degree > static_cast<int>(word.size())) return false;

    std::vector<int> positions;
    positions.reserve(static_cast<size_t>(degree));
    for (int p = 0; p < static_cast<int>(word.size()); ++p) {
        const auto inverse = g.alpha(-(static_cast<int>(word.size())-1-p));
        std::uint8_t value = locator[static_cast<size_t>(degree)];
        for (int i = degree-1; i >= 0; --i)
            value = g.mul(value, inverse) ^ locator[static_cast<size_t>(i)];
        if (!value) positions.push_back(p);
    }
    if (static_cast<int>(positions.size()) != degree) return false;

    // Risolve S_j = somma(magnitudine_i * posizione_i^j) nel campo GF(256).
    std::vector<std::vector<std::uint8_t>> rows(static_cast<size_t>(degree),
                                                  std::vector<std::uint8_t>(static_cast<size_t>(degree+1),0));
    for (int j = 0; j < degree; ++j) {
        rows[static_cast<size_t>(j)][static_cast<size_t>(degree)] = s[static_cast<size_t>(j)];
        for (int i = 0; i < degree; ++i) {
            const int exponent = (static_cast<int>(word.size()) - 1 - positions[static_cast<size_t>(i)]) * j;
            rows[static_cast<size_t>(j)][static_cast<size_t>(i)] = g.alpha(exponent);
        }
    }
    for (int col = 0; col < degree; ++col) {
        int pivot = col;
        while (pivot < degree && !rows[static_cast<size_t>(pivot)][static_cast<size_t>(col)]) ++pivot;
        if (pivot == degree) return false;
        std::swap(rows[static_cast<size_t>(pivot)], rows[static_cast<size_t>(col)]);
        const auto divisor = rows[static_cast<size_t>(col)][static_cast<size_t>(col)];
        for (int k = col; k <= degree; ++k)
            rows[static_cast<size_t>(col)][static_cast<size_t>(k)] =
                g.div(rows[static_cast<size_t>(col)][static_cast<size_t>(k)], divisor);
        for (int row = 0; row < degree; ++row) if (row != col) {
            const auto factor = rows[static_cast<size_t>(row)][static_cast<size_t>(col)];
            for (int k = col; k <= degree; ++k)
                rows[static_cast<size_t>(row)][static_cast<size_t>(k)] ^=
                    g.mul(factor, rows[static_cast<size_t>(col)][static_cast<size_t>(k)]);
        }
    }
    for (int i = 0; i < degree; ++i)
        word[static_cast<size_t>(positions[static_cast<size_t>(i)])] ^=
            rows[static_cast<size_t>(i)][static_cast<size_t>(degree)];
    const auto check = syndromes(word, ecc);
    return std::all_of(check.begin(), check.end(), [](auto x) { return x == 0; });
}

inline bool deinterleave_and_correct(const std::vector<std::uint8_t>& stream,
                                     const Blocks& info, std::vector<std::uint8_t>& data) {
    std::vector<std::vector<std::uint8_t>> blocks;
    std::vector<int> lengths;
    for (int i = 0; i < info.group1; ++i) lengths.push_back(info.data1);
    for (int i = 0; i < info.group2; ++i) lengths.push_back(info.data2);
    for (int length : lengths) blocks.emplace_back(static_cast<size_t>(length + info.ecc), 0);
    size_t index = 0;
    const int longest = std::max(info.data1, info.data2);
    for (int offset = 0; offset < longest; ++offset)
        for (size_t block = 0; block < blocks.size(); ++block)
            if (offset < lengths[block]) {
                if (index >= stream.size()) return false;
                blocks[block][static_cast<size_t>(offset)] = stream[index++];
            }
    for (int offset = 0; offset < info.ecc; ++offset)
        for (size_t block = 0; block < blocks.size(); ++block) {
            if (index >= stream.size()) return false;
            blocks[block][static_cast<size_t>(lengths[block]+offset)] = stream[index++];
        }
    if (index != stream.size()) return false;
    data.clear();
    for (size_t block = 0; block < blocks.size(); ++block) {
        if (!correct_block(blocks[block], info.ecc)) return false;
        data.insert(data.end(), blocks[block].begin(), blocks[block].begin() + lengths[block]);
    }
    return true;
}

struct Bits {
    const std::vector<std::uint8_t>& bytes;
    size_t position = 0;
    bool get(int count, unsigned& result) {
        if (count < 0 || count > 24 || position + static_cast<size_t>(count) > bytes.size()*8) return false;
        result = 0;
        for (int i = 0; i < count; ++i, ++position)
            result = (result << 1) | ((bytes[position/8] >> (7-position%8)) & 1u);
        return true;
    }
};

inline bool valid_utf8(std::string_view input) {
    for (size_t i = 0; i < input.size();) {
        const auto lead = static_cast<std::uint8_t>(input[i]);
        int size = 0;
        if (lead < 0x80) size = 1;
        else if (lead >= 0xc2 && lead <= 0xdf) size = 2;
        else if (lead >= 0xe0 && lead <= 0xef) size = 3;
        else if (lead >= 0xf0 && lead <= 0xf4) size = 4;
        else return false;
        if (i + static_cast<size_t>(size) > input.size()) return false;
        for (int j = 1; j < size; ++j)
            if ((static_cast<std::uint8_t>(input[i+static_cast<size_t>(j)]) & 0xc0) != 0x80) return false;
        if (size >= 3) {
            const auto second = static_cast<std::uint8_t>(input[i+1]);
            if ((lead == 0xe0 && second < 0xa0) || (lead == 0xed && second >= 0xa0) ||
                (lead == 0xf0 && second < 0x90) || (lead == 0xf4 && second >= 0x90)) return false;
        }
        i += static_cast<size_t>(size);
    }
    return true;
}

inline std::string latin1_to_utf8(std::string_view input) {
    std::string output;
    for (unsigned char c : input) {
        if (c < 0x80) output.push_back(static_cast<char>(c));
        else { output.push_back(static_cast<char>(0xc0 | (c >> 6)));
               output.push_back(static_cast<char>(0x80 | (c & 0x3f))); }
    }
    return output;
}

inline bool parse_payload(const std::vector<std::uint8_t>& data, int version, QrPayload& out) {
    static constexpr std::string_view alphabet = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ $%*+-./:";
    Bits input{data};
    out.text.clear();
    int eci = -1;
    bool fnc1 = false;
    while (input.position + 4 <= data.size()*8) {
        unsigned mode = 0;
        if (!input.get(4, mode)) return false;
        if (mode == 0) return !out.text.empty();
        if (mode == 7) {
            unsigned first = 0;
            if (!input.get(8, first)) return false;
            if ((first & 0x80) == 0) eci = static_cast<int>(first);
            else if ((first & 0xc0) == 0x80) {
                unsigned next = 0; if (!input.get(8, next)) return false;
                eci = static_cast<int>(((first & 0x3f) << 8) | next);
            } else if ((first & 0xe0) == 0xc0) {
                unsigned next = 0; if (!input.get(16, next)) return false;
                eci = static_cast<int>(((first & 0x1f) << 16) | next);
            } else return false;
            continue;
        }
        if (mode == 3) { unsigned ignored = 0; if (!input.get(16, ignored)) return false; continue; }
        if (mode == 5 || mode == 9) {
            fnc1 = true;
            if (mode == 9) { unsigned ignored = 0; if (!input.get(8, ignored)) return false; }
            continue;
        }
        if (mode != 1 && mode != 2 && mode != 4) return false;
        const int group = version <= 9 ? 0 : (version <= 26 ? 1 : 2);
        constexpr int count_bits[3][3] = {{10,12,14},{9,11,13},{8,16,16}};
        const int mode_index = mode == 1 ? 0 : (mode == 2 ? 1 : 2);
        unsigned count = 0;
        if (!input.get(count_bits[mode_index][group], count)) return false;
        if (count > data.size()*8) return false;
        if (mode == 1) {
            while (count >= 3) {
                unsigned value = 0; if (!input.get(10,value) || value >= 1000) return false;
                out.text.push_back(static_cast<char>('0' + value/100));
                out.text.push_back(static_cast<char>('0' + value/10%10));
                out.text.push_back(static_cast<char>('0' + value%10));
                count -= 3;
            }
            if (count) {
                unsigned value = 0; if (!input.get(count == 2 ? 7 : 4,value) || value >= (count == 2 ? 100u : 10u)) return false;
                if (count == 2) out.text.push_back(static_cast<char>('0' + value/10));
                out.text.push_back(static_cast<char>('0' + value%10));
            }
        } else if (mode == 2) {
            std::string chunk;
            while (count >= 2) {
                unsigned value = 0; if (!input.get(11,value) || value >= 45*45) return false;
                chunk.push_back(alphabet[value/45]); chunk.push_back(alphabet[value%45]);
                count -= 2;
            }
            if (count) {
                unsigned value = 0; if (!input.get(6,value) || value >= 45) return false;
                chunk.push_back(alphabet[value]);
            }
            if (fnc1) {
                for (size_t i = 0; i < chunk.size(); ++i) {
                    if (chunk[i] == '%') {
                        if (i+1 < chunk.size() && chunk[i+1] == '%') { out.text.push_back('%'); ++i; }
                        else out.text.push_back('\x1d');
                    } else out.text.push_back(chunk[i]);
                }
            } else out.text += chunk;
        } else {
            std::string bytes;
            bytes.reserve(count);
            for (unsigned i = 0; i < count; ++i) {
                unsigned byte = 0; if (!input.get(8, byte)) return false;
                bytes.push_back(static_cast<char>(byte));
            }
            if (eci == 26) {
                if (!valid_utf8(bytes)) return false;
                out.text += bytes;
            } else if (eci == 3 || (eci == -1 && !valid_utf8(bytes))) {
                out.text += latin1_to_utf8(bytes);
            } else if (eci == -1) out.text += bytes;
            else return false;
        }
    }
    return !out.text.empty();
}

inline bool decode_oriented(const std::vector<std::uint8_t>& image, int side, QrPayload& out) {
    if (!finder_ok(image, side)) return false;
    const int version = (side - 17) / 4;
    if (!version_ok(image, side, version)) return false;
    const int format_a = read_format_a(image, side);
    const int format_b = read_format_b(image, side);
    struct Candidate { int data, distance; };
    std::vector<Candidate> formats;
    for (int data = 0; data < 32; ++data) {
        const int code = format_code(data);
        const int distance = std::min(hamming(code, format_a), hamming(code, format_b));
        if (distance <= 3) formats.push_back({data,distance});
    }
    std::sort(formats.begin(), formats.end(), [](const Candidate& a, const Candidate& b) {
        return a.distance < b.distance;
    });
    for (const auto& candidate : formats) {
        int level = -1;
        switch (candidate.data >> 3) {
        case 1: level = 0; break; // L
        case 0: level = 1; break; // M
        case 3: level = 2; break; // Q
        case 2: level = 3; break; // H
        }
        if (level < 0) continue;
        const auto info = kBlocks[static_cast<size_t>(version)][static_cast<size_t>(level)];
        const int expected = info.group1 * (info.data1 + info.ecc) +
                             info.group2 * (info.data2 + info.ecc);
        const auto words = read_codewords(image, side, version, candidate.data & 7, expected);
        if (words.empty()) continue;
        std::vector<std::uint8_t> data;
        if (deinterleave_and_correct(words, info, data) && parse_payload(data, version, out)) return true;
    }
    return false;
}

inline std::vector<std::uint8_t> rotate_clockwise(const std::vector<std::uint8_t>& image, int side) {
    std::vector<std::uint8_t> rotated(image.size());
    for (int r = 0; r < side; ++r) for (int c = 0; c < side; ++c)
        rotated[static_cast<size_t>(c) * side + (side-1-r)] = at(image, side, r, c);
    return rotated;
}

inline std::vector<std::uint8_t> mirror_horizontal(const std::vector<std::uint8_t>& image, int side) {
    std::vector<std::uint8_t> mirrored(image.size());
    for (int r = 0; r < side; ++r) for (int c = 0; c < side; ++c)
        mirrored[static_cast<size_t>(r) * side + (side-1-c)] = at(image, side, r, c);
    return mirrored;
}

} // namespace qr

inline bool decode_qr_modules(const std::vector<std::uint8_t>& modules, int side, QrPayload& out) {
    if (side < 21 || side > 177 || (side - 17) % 4 != 0 ||
        modules.size() != static_cast<size_t>(side) * side) return false;
    auto oriented = modules;
    for (int mirrored = 0; mirrored < 2; ++mirrored) {
        for (int turn = 0; turn < 4; ++turn) {
            if (qr::decode_oriented(oriented, side, out)) return true;
            oriented = qr::rotate_clockwise(oriented, side);
        }
        oriented = qr::mirror_horizontal(oriented, side);
    }
    out.text.clear();
    return false;
}

} // namespace miraOCR::detail

// Modulo interno originale: frame_prediction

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

// Modulo interno originale: parallel_decoder

// Worker persistente C++17/STL. I job sono eseguiti FIFO; una eccezione nel
// job arriva tramite std::future e non termina il worker. Nessun thread detached.
// Se il job prende in prestito un Frame, il chiamante DEVE fare get()/wait()
// anche quando un'altra fase dello scan lancia eccezione, prima di liberare
// o riutilizzare i pixel. Il pool non conserva risultati di frame precedenti.

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

namespace miraOCR::detail {

class ParallelDecoderPool {
public:
    explicit ParallelDecoderPool(unsigned worker_count = 1) {
        const unsigned count = std::clamp(worker_count, 1u, 8u);
        workers_.reserve(count);
        try {
            for (unsigned i = 0; i < count; ++i)
                workers_.emplace_back([this] { run(); });
        } catch (...) {
            {
                std::lock_guard<std::mutex> guard(mutex_);
                stopping_ = true;
            }
            ready_.notify_all();
            for (auto& worker : workers_) if (worker.joinable()) worker.join();
            throw;
        }
    }

    ~ParallelDecoderPool() {
        {
            std::lock_guard<std::mutex> guard(mutex_);
            stopping_ = true;
        }
        ready_.notify_all();
        for (auto& worker : workers_) if (worker.joinable()) worker.join();
    }

    ParallelDecoderPool(const ParallelDecoderPool&) = delete;
    ParallelDecoderPool& operator=(const ParallelDecoderPool&) = delete;
    ParallelDecoderPool(ParallelDecoderPool&&) = delete;
    ParallelDecoderPool& operator=(ParallelDecoderPool&&) = delete;

    template <class Fn>
    auto submit(Fn&& callable) -> std::future<std::invoke_result_t<Fn>> {
        static_assert(std::is_invocable_v<Fn>, "Il job del decoder non accetta argomenti");
        using Result = std::invoke_result_t<Fn>;
        auto task = std::make_shared<std::packaged_task<Result()>>(std::forward<Fn>(callable));
        auto future = task->get_future();
        {
            std::lock_guard<std::mutex> guard(mutex_);
            if (stopping_) throw std::runtime_error("ParallelDecoderPool in chiusura");
            jobs_.emplace_back([task]() mutable { (*task)(); });
        }
        ready_.notify_one();
        return future;
    }

private:
    void run() {
        for (;;) {
            std::function<void()> job;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                ready_.wait(lock, [this] { return stopping_ || !jobs_.empty(); });
                if (jobs_.empty()) {
                    if (stopping_) return;
                    continue;
                }
                job = std::move(jobs_.front());
                jobs_.pop_front();
            }
            job(); // packaged_task cattura l'eccezione nel suo future
        }
    }

    std::mutex mutex_;
    std::condition_variable ready_;
    std::deque<std::function<void()>> jobs_;
    std::vector<std::thread> workers_;
    bool stopping_ = false;
};

} // namespace miraOCR::detail


#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <unordered_set>

namespace miraOCR {
namespace {

constexpr int kLeftL[10][4] = {
    {3,2,1,1}, {2,2,2,1}, {2,1,2,2}, {1,4,1,1}, {1,1,3,2},
    {1,2,3,1}, {1,1,1,4}, {1,3,1,2}, {1,2,1,3}, {3,1,1,2}
};
constexpr int kLeftG[10][4] = {
    {1,1,2,3}, {1,2,2,2}, {2,2,1,2}, {1,1,4,1}, {2,3,1,1},
    {1,3,2,1}, {4,1,1,1}, {2,1,3,1}, {3,1,2,1}, {2,1,1,3}
};
constexpr const char* kParity[10] = {
    "LLLLLL", "LLGLGG", "LLGGLG", "LLGGGL", "LGLLGG",
    "LGGLLG", "LGGGLL", "LGLGLG", "LGLGGL", "LGGLGL"
};

double clamp01(double n) { return std::clamp(n, 0.0, 1.0); }

int bytes_per_pixel(PixelFormat format) {
    switch (format) {
    case PixelFormat::Gray8: return 1;
    case PixelFormat::RGB24: return 3;
    case PixelFormat::RGBA32: return 4;
    }
    throw std::invalid_argument("pixel format non valido");
}

int checked_stride(const Frame& frame) {
    if (!frame.data || frame.width <= 0 || frame.height <= 0 ||
        frame.width > 65535 || frame.height > 65535 ||
        static_cast<std::uint64_t>(frame.width) * frame.height > 64u * 1024u * 1024u)
        throw std::invalid_argument("frame nullo o dimensioni non valide");
    const int bpp = bytes_per_pixel(frame.format);
    if (frame.width > std::numeric_limits<int>::max() / bpp)
        throw std::invalid_argument("frame troppo largo");
    const int row = frame.width * bpp;
    const int stride = frame.stride == 0 ? row : frame.stride;
    if (stride < row) throw std::invalid_argument("stride inferiore alla larghezza della riga");
    return stride;
}

std::string normalize_name(std::string s) {
    std::string out;
    for (unsigned char c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<unsigned char>(c - 'A' + 'a');
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) out.push_back(static_cast<char>(c));
    }
    return out;
}

bool permits_native_format(const ScanOptions& options, const std::string& format) {
    if (options.formats.empty()) return true;
    const std::string wanted = normalize_name(format);
    for (const auto& f : options.formats)
        if (normalize_name(f) == wanted || normalize_name(f) == "eanupc") return true;
    return false;
}

std::vector<std::uint8_t> as_gray(const Frame& frame, int stride) {
    std::vector<std::uint8_t> gray(static_cast<size_t>(frame.width) * frame.height);
    for (int y = 0; y < frame.height; ++y) {
        const auto* src = frame.data + static_cast<size_t>(y) * stride;
        auto* dst = gray.data() + static_cast<size_t>(y) * frame.width;
        if (frame.format == PixelFormat::Gray8) {
            std::memcpy(dst, src, static_cast<size_t>(frame.width));
        } else {
            const int bpp = bytes_per_pixel(frame.format);
            for (int x = 0; x < frame.width; ++x) {
                const auto* p = src + static_cast<size_t>(x) * bpp;
                dst[x] = static_cast<std::uint8_t>((306 * p[0] + 601 * p[1] + 117 * p[2] + 512) >> 10);
            }
        }
    }
    return gray;
}

// Il seguente decoder EAN e la stabilizzazione piu' sotto sono estratti e resi
// indipendenti da rest_VISION_SCAN.cpp. Legge EAN-13 e UPC-A su righe gray8.
double relative_error(const double* observed, const int* expected, int count) {
    double error = 0, weight = 0;
    for (int i = 0; i < count; ++i) {
        error += std::abs(observed[i] - expected[i]);
        weight += expected[i];
    }
    return weight ? error / weight : 999.0;
}

bool match_digit(const int* runs, const int patterns[10][4], int& digit, double& error) {
    const int total = runs[0] + runs[1] + runs[2] + runs[3];
    if (total <= 0) return false;
    double scaled[4];
    for (int i = 0; i < 4; ++i) scaled[i] = runs[i] * 7.0 / total;
    digit = -1; error = 999.0;
    for (int i = 0; i < 10; ++i) {
        const double current = relative_error(scaled, patterns[i], 4);
        if (current < error) { error = current; digit = i; }
    }
    return digit >= 0;
}

char ean_check_digit(const char* digits12) {
    int sum = 0;
    for (int i = 0; i < 12; ++i) sum += (digits12[i] - '0') * (i % 2 ? 3 : 1);
    return static_cast<char>('0' + (10 - sum % 10) % 10);
}

bool decode_ean_window(const std::vector<int>& runs, const std::vector<std::uint8_t>& colors,
                       const std::vector<int>& starts, size_t offset, int y,
                       int width, int height, Code& out) {
    if (offset + 59 > runs.size() || colors[offset] != 1) return false;
    int total_width = 0;
    for (size_t i = offset; i < offset + 59; ++i) total_width += runs[i];
    if (total_width <= 40) return false;
    const double module = total_width / 95.0;
    const int guard1[3] = {1,1,1}, guard2[5] = {1,1,1,1,1};
    const double start[3] = {runs[offset] / module, runs[offset+1] / module, runs[offset+2] / module};
    const double middle[5] = {runs[offset+27] / module, runs[offset+28] / module, runs[offset+29] / module,
                              runs[offset+30] / module, runs[offset+31] / module};
    const double end[3] = {runs[offset+56] / module, runs[offset+57] / module, runs[offset+58] / module};
    const double guard_error = std::max({relative_error(start, guard1, 3),
                                         relative_error(middle, guard2, 5), relative_error(end, guard1, 3)});
    if (guard_error > 0.42) return false;
    char parity[7] = {}, digits[14] = {};
    double total_error = guard_error;
    for (int i = 0; i < 6; ++i) {
        const int* group = &runs[offset + 3 + static_cast<size_t>(i * 4)];
        int l = -1, g = -1; double el = 999, eg = 999;
        if (!match_digit(group, kLeftL, l, el) || !match_digit(group, kLeftG, g, eg)) return false;
        if (std::min(el, eg) > 0.40) return false;
        const bool use_g = eg < el;
        digits[i+1] = static_cast<char>('0' + (use_g ? g : l));
        parity[i] = use_g ? 'G' : 'L';
        total_error += std::min(el, eg);
    }
    int first = -1;
    for (int i = 0; i < 10; ++i) if (std::strncmp(parity, kParity[i], 6) == 0) { first = i; break; }
    if (first < 0) return false;
    digits[0] = static_cast<char>('0' + first);
    for (int i = 0; i < 6; ++i) {
        const int* group = &runs[offset + 32 + static_cast<size_t>(i * 4)];
        int digit = -1; double error = 999;
        if (!match_digit(group, kLeftL, digit, error) || error > 0.40) return false;
        digits[i+7] = static_cast<char>('0' + digit);
        total_error += error;
    }
    if (ean_check_digit(digits) != digits[12]) return false;
    const bool upc = digits[0] == '0';
    out.format = upc ? "upc_a" : "ean_13";
    out.text.assign(digits + (upc ? 1 : 0), digits + 13);
    const int x0 = starts[offset], x1 = starts[offset+58] + runs[offset+58];
    const int box_height = std::max(18, static_cast<int>(std::round(height * 0.24)));
    const double bx = clamp01(static_cast<double>(x0) / width);
    const double by = clamp01(static_cast<double>(std::max(0, y - box_height/2)) / height);
    out.box = {bx, by,
               std::min(1.0 - bx, clamp01(static_cast<double>(x1 - x0) / width)),
               std::min(1.0 - by, clamp01(static_cast<double>(box_height) / height))};
    out.confidence = std::min(0.999, std::max(0.0, 0.985 - std::min(0.72, total_error / 14.0 * 0.62)));
    return true;
}

std::vector<Code> scan_native_ean(const Frame& frame, int stride, const ScanOptions& options) {
    std::vector<Code> out;
    if (frame.width <= 32 || frame.height <= 16) return out;
    std::vector<std::uint8_t> converted;
    const std::uint8_t* gray = frame.data;
    int gray_stride = stride;
    if (frame.format != PixelFormat::Gray8) {
        converted = as_gray(frame, stride);
        gray = converted.data();
        gray_stride = frame.width;
    }
    std::unordered_set<std::string> seen;
    for (double ratio : {0.34, 0.50, 0.66}) {
        const int y = std::clamp(static_cast<int>(std::round(frame.height * ratio)), 0, frame.height-1);
        const auto* row = gray + static_cast<size_t>(y) * gray_stride;
        std::uint8_t min_v = 255, max_v = 0;
        for (int x = 0; x < frame.width; ++x) { min_v = std::min(min_v, row[x]); max_v = std::max(max_v, row[x]); }
        if (static_cast<int>(max_v) - min_v < 24) continue;
        const int threshold = min_v + (max_v - min_v) / 2;
        std::vector<std::uint8_t> bits(static_cast<size_t>(frame.width));
        for (int x = 0; x < frame.width; ++x) bits[x] = row[x] < threshold;
        std::vector<std::uint8_t> smooth = bits;
        for (int x = 1; x + 1 < frame.width; ++x)
            if (bits[x-1] == bits[x+1] && bits[x] != bits[x-1]) smooth[x] = bits[x-1];
        std::vector<int> runs, starts;
        std::vector<std::uint8_t> colors;
        std::uint8_t color = smooth[0]; int count = 1, start = 0;
        for (int x = 1; x < frame.width; ++x) {
            if (smooth[x] == color) { ++count; continue; }
            runs.push_back(count); starts.push_back(start); colors.push_back(color);
            color = smooth[x]; count = 1; start = x;
        }
        runs.push_back(count); starts.push_back(start); colors.push_back(color);
        for (size_t i = 0; i + 58 < runs.size(); ++i) {
            Code hit;
            if (!decode_ean_window(runs, colors, starts, i, y, frame.width, frame.height, hit)) continue;
            if (!permits_native_format(options, hit.format)) continue;
            if (!seen.insert(hit.format + "|" + hit.text).second) continue;
            out.push_back(std::move(hit));
            if (options.mode == Mode::Single || out.size() >= options.max_codes) return out;
        }
        if (!out.empty()) break;
    }
    return out;
}

std::unordered_set<std::string> requested_formats(const ScanOptions& options) {
    std::unordered_set<std::string> requested;
    for (const auto& name : options.formats) {
        std::string key = normalize_name(name);
        if (key == "qr") key = "qrcode";
        if (key == "eanupc") {
            requested.insert("ean13"); requested.insert("ean8");
            requested.insert("upca"); requested.insert("upce");
            continue;
        }
        if (key != "ean13" && key != "ean8" && key != "upca" && key != "upce" &&
            key != "code128" && key != "code39" && key != "qrcode")
            throw std::invalid_argument("formato non supportato: " + name);
        requested.insert(std::move(key));
    }
    return requested;
}

std::vector<Code> scan_multi(const Frame& frame, int stride, const ScanOptions& options,
                             const std::unordered_set<std::string>& requested) {
    const auto enabled = [&](const char* name) {
        return requested.empty() || requested.count(normalize_name(name)) != 0;
    };
    std::vector<std::uint8_t> converted;
    const std::uint8_t* gray = frame.data;
    int gray_stride = stride;
    if (frame.format != PixelFormat::Gray8) {
        converted = as_gray(frame, stride);
        gray = converted.data();
        gray_stride = frame.width;
    }
    const unsigned limit = options.mode == Mode::Single ? 1u : options.max_codes;
    std::vector<Code> out;
    const bool quick_multi_roi = options.mode == Mode::AugmentedReality &&
                                 frame.width <= 320 && frame.height <= 320;
    if ((options.mode == Mode::Single || quick_multi_roi) && enabled("qr_code") &&
        detail::quick_qr_hint(gray, frame.width, frame.height, gray_stride)) {
        const auto quick_candidates = detail::quick_qr_candidates(gray, frame.width,
                                                                   frame.height, gray_stride, 1);
        for (const auto& candidate : quick_candidates) {
            detail::QrPayload payload;
            if (!detail::decode_qr_modules(candidate.modules, candidate.side, payload) || payload.text.empty())
                continue;
            const double bx = clamp01(candidate.x / frame.width);
            const double by = clamp01(candidate.y / frame.height);
            Code code;
            code.format = "qr_code";
            code.text = std::move(payload.text);
            code.box = {bx, by,
                        std::min(1.0 - bx, clamp01(candidate.w / frame.width)),
                        std::min(1.0 - by, clamp01(candidate.h / frame.height))};
            code.confidence = 1.0;
            if (code.box.w > 0 && code.box.h > 0 &&
                (options.mode == Mode::Single ||
                 detail::quick_qr_covers_all_edges(gray, frame.width, frame.height,
                                                   gray_stride, candidate)))
                return {std::move(code)};
        }
    }
    const bool linear_enabled = enabled("ean_13") || enabled("ean_8") || enabled("upc_a") ||
                                enabled("upc_e") || enabled("code_128") || enabled("code_39");
    const bool qr_enabled = enabled("qr_code");
    const bool linear_possible = linear_enabled &&
        detail::may_have_linear_code(gray, frame.width, frame.height, gray_stride);
    const unsigned qr_budget = std::min(48u, std::max(12u, limit * 4u));
    const auto query_qr = [gray, width = frame.width, height = frame.height,
                           gray_stride, qr_budget, fast_single = options.mode == Mode::Single]() {
        return detail::find_qr_candidates_validated(
            gray, width, height, gray_stride, qr_budget,
            [](const detail::QrCandidate& candidate) {
                detail::QrPayload payload;
                return detail::decode_qr_modules(candidate.modules, candidate.side, payload) &&
                       !payload.text.empty();
            }, fast_single);
    };
    std::future<std::vector<detail::QrCandidate>> qr_future;
    const bool parallel_qr = options.mode == Mode::AugmentedReality && linear_possible &&
                             qr_enabled && static_cast<std::uint64_t>(frame.width) * frame.height >= 100000;
    if (parallel_qr) {
        static detail::ParallelDecoderPool qr_pool(1);
        qr_future = qr_pool.submit(query_qr);
    }
    try {
    if (linear_enabled) {
        const unsigned linear_budget = options.mode == Mode::Single && requested.empty()
            ? 1u : std::min(128u, std::max(32u, limit * 4u));
        std::vector<detail::LinearHit> hits;
        if (linear_possible)
            hits = detail::scan_linear(gray, frame.width, frame.height,
                                       gray_stride, linear_budget);
        hits.erase(std::remove_if(hits.begin(), hits.end(), [&](const detail::LinearHit& hit) {
            return !enabled(hit.format.c_str());
        }), hits.end());
        if (options.thorough_photo && hits.size() < limit &&
            (enabled("ean_13") || enabled("ean_8") || enabled("upc_a") || enabled("upc_e"))) {
            auto extra = detail::scan_linear_photo_extra(gray, frame.width, frame.height,
                                                          gray_stride, limit, hits);
            for (auto& hit : extra) hits.push_back(std::move(hit));
        }
        for (auto& hit : hits) {
            if (!enabled(hit.format.c_str())) continue;
            const double bx = clamp01(hit.x / frame.width);
            const double by = clamp01(hit.y / frame.height);
            Code code;
            code.format = std::move(hit.format);
            code.text = std::move(hit.text);
            code.box = {bx, by,
                        std::min(1.0 - bx, clamp01(hit.w / frame.width)),
                        std::min(1.0 - by, clamp01(hit.h / frame.height))};
            code.confidence = hit.confidence;
            if (!code.text.empty() && code.box.w > 0 && code.box.h > 0)
                out.push_back(std::move(code));
        }
        if (options.mode == Mode::Single && !out.empty()) {
            out.resize(1);
            return out;
        }
    }
    } catch (...) {
        if (qr_future.valid()) qr_future.wait(); // il job usa pixel del frame in prestito
        throw;
    }
    if (out.empty() && qr_enabled && !qr_future.valid()) {
        const auto edges = detail::summarize_until_strong_gray8(gray, frame.width,
                                                                 frame.height, gray_stride);
        if (edges.valid && edges.complete && !edges.has_strong_edge && edges.span() < 48)
            return out; // anche il detector QR completo tornerebbe vuoto
    }
    if (qr_enabled) {
        const auto candidates = qr_future.valid() ? qr_future.get() : query_qr();
        for (const auto& candidate : candidates) {
            detail::QrPayload payload;
            if (!detail::decode_qr_modules(candidate.modules, candidate.side, payload) || payload.text.empty())
                continue;
            const double bx = clamp01(candidate.x / frame.width);
            const double by = clamp01(candidate.y / frame.height);
            Code code;
            code.format = "qr_code";
            code.text = std::move(payload.text);
            code.box = {bx, by,
                        std::min(1.0 - bx, clamp01(candidate.w / frame.width)),
                        std::min(1.0 - by, clamp01(candidate.h / frame.height))};
            code.confidence = 1.0;
            bool duplicate = false;
            for (const auto& prior : out) {
                if (prior.format != code.format || prior.text != code.text) continue;
                const double ix = std::max(0.0, std::min(prior.box.x+prior.box.w,code.box.x+code.box.w) -
                                               std::max(prior.box.x,code.box.x));
                const double iy = std::max(0.0, std::min(prior.box.y+prior.box.h,code.box.y+code.box.h) -
                                               std::max(prior.box.y,code.box.y));
                const double uni = prior.box.w*prior.box.h + code.box.w*code.box.h - ix*iy;
                if (uni > 0 && ix*iy/uni > 0.65) { duplicate = true; break; }
            }
            if (!duplicate && code.box.w > 0 && code.box.h > 0)
                out.push_back(std::move(code));
        }
    }
    if (out.size() > limit) out.resize(limit);
    return out;
}

double overlap_score(const Code& stable, const Code& incoming) {
    if (stable.text != incoming.text || stable.format != incoming.format) return 0.0;
    const auto& a = stable.box; const auto& b = incoming.box;
    const double iw = std::max(0.0, std::min(a.x+a.w, b.x+b.w) - std::max(a.x,b.x));
    const double ih = std::max(0.0, std::min(a.y+a.h, b.y+b.h) - std::max(a.y,b.y));
    const double inter = iw * ih;
    const double uni = a.w*a.h + b.w*b.h - inter;
    const double iou = uni > 0 ? inter / uni : 0;
    const double dx = (a.x+a.w*0.5) - (b.x+b.w*0.5);
    const double dy = (a.y+a.h*0.5) - (b.y+b.h*0.5);
    const double center = 1.0 - std::min(1.0, std::sqrt(dx*dx+dy*dy)*2.0);
    return std::max(iou, center*0.75);
}

} // namespace

std::vector<Code> Scanner::scan(const Frame& frame, const ScanOptions& options) const {
    const int stride = checked_stride(frame);
    if (options.max_codes == 0) throw std::invalid_argument("max_codes deve essere > 0");
    if (options.engine == Engine::NativeEan) return scan_native_ean(frame, stride, options);
    if (options.engine != Engine::MultiFormat) throw std::invalid_argument("motore non valido");
    const auto requested = requested_formats(options);
    // Nel caso singolo che ammette EAN/UPC, il percorso originario termina
    // appena trova un simbolo valido; evita la ricerca completa QR/1D.
    if (options.mode == Mode::Single &&
        (requested.empty() || requested.count("ean13") || requested.count("upca")) &&
        (frame.format != PixelFormat::Gray8 ||
         detail::possible_ean_on_fast_rows(frame.data, frame.width, frame.height, stride))) {
        auto quick = scan_native_ean(frame, stride, options);
        if (!quick.empty()) return quick;
    }
    return scan_multi(frame, stride, options, requested);
}

Tracker::Tracker(unsigned stable_hits, std::int64_t ttl_ms)
    : stable_hits_(std::max(1u, stable_hits)), ttl_ms_(std::max<std::int64_t>(1, ttl_ms)) {}

std::vector<Code> Tracker::update(const std::vector<Code>& detections, std::int64_t timestamp_ms) {
    if (!tracks_.empty() && timestamp_ms < tracks_.front().last_seen_ms) tracks_.clear();
    tracks_.erase(std::remove_if(tracks_.begin(), tracks_.end(), [this, timestamp_ms](const Track& t) {
        return timestamp_ms - t.last_seen_ms > ttl_ms_;
    }), tracks_.end());
    std::vector<bool> used(tracks_.size(), false);
    for (const auto& detection : detections) {
        if (detection.format.empty() || detection.text.empty() || detection.box.w <= 0 || detection.box.h <= 0) continue;
        size_t best = tracks_.size(); double score = 0;
        for (size_t i = 0; i < tracks_.size(); ++i) {
            if (used[i]) continue;
            const double current = overlap_score(tracks_[i].code, detection);
            if (current > score) { score = current; best = i; }
        }
        if (best < tracks_.size() && score >= 0.32) {
            auto& target = tracks_[best];
            const double alpha = target.code.hits >= 4 ? 0.28 : 0.45;
            target.code.box.x = target.code.box.x*(1-alpha) + detection.box.x*alpha;
            target.code.box.y = target.code.box.y*(1-alpha) + detection.box.y*alpha;
            target.code.box.w = target.code.box.w*(1-alpha) + detection.box.w*alpha;
            target.code.box.h = target.code.box.h*(1-alpha) + detection.box.h*alpha;
            target.code.confidence = std::max(target.code.confidence*0.84, detection.confidence);
            ++target.code.hits;
            target.last_seen_ms = timestamp_ms;
            used[best] = true;
        } else if (tracks_.size() < 48) {
            Track fresh;
            fresh.code = detection;
            fresh.code.hits = 1;
            fresh.last_seen_ms = timestamp_ms;
            tracks_.push_back(std::move(fresh));
            used.push_back(true);
        }
    }
    std::vector<Code> out;
    out.reserve(tracks_.size());
    for (const auto& t : tracks_) {
        Code code = t.code;
        code.stable = code.hits >= stable_hits_;
        out.push_back(std::move(code));
    }
    return out;
}

void Tracker::reset() { tracks_.clear(); }

ArSession::ArSession(unsigned stable_hits, std::int64_t ttl_ms)
    : tracker_(stable_hits, ttl_ms) {}

std::vector<Code> ArSession::process(const Frame& frame, std::int64_t timestamp_ms, ScanOptions options) {
    options.mode = Mode::AugmentedReality;
    return tracker_.update(scanner_.scan(frame, options), timestamp_ms);
}

void ArSession::reset() { tracker_.reset(); }

PredictiveArSession::PredictiveArSession(unsigned stable_hits, std::int64_t ttl_ms,
                                         unsigned full_refresh_every)
    : tracker_(stable_hits, ttl_ms),
      predictor_(std::make_unique<detail::FramePredictor>(full_refresh_every)) {}

PredictiveArSession::~PredictiveArSession() = default;
PredictiveArSession::PredictiveArSession(PredictiveArSession&&) noexcept = default;
PredictiveArSession& PredictiveArSession::operator=(PredictiveArSession&&) noexcept = default;

PredictiveFrameResult PredictiveArSession::process(const Frame& frame,
                                                   std::int64_t timestamp_ms,
                                                   ScanOptions options) {
    const int stride = checked_stride(frame);
    if (options.max_codes == 0) throw std::invalid_argument("max_codes deve essere > 0");
    if (options.engine != Engine::MultiFormat && options.engine != Engine::NativeEan)
        throw std::invalid_argument("motore non valido");
    const auto parsed_formats = requested_formats(options);
    std::vector<std::string> normalized_formats(parsed_formats.begin(), parsed_formats.end());
    std::sort(normalized_formats.begin(), normalized_formats.end());
    if (has_options_ && (normalized_formats != last_formats_ ||
                         options.engine != last_engine_ || options.max_codes != last_max_codes_ ||
                         options.thorough_photo != last_thorough_photo_))
        reset(); // allargare/restringere il catalogo richiede un frame pieno
    last_formats_ = std::move(normalized_formats);
    last_engine_ = options.engine;
    last_max_codes_ = options.max_codes;
    last_thorough_photo_ = options.thorough_photo;
    has_options_ = true;
    options.mode = Mode::AugmentedReality;
    if (options.max_codes > 48) {
        predictor_->reset(); // il Tracker tiene al massimo 48 box; qui rileggiamo tutto
        PredictiveFrameResult result;
        result.detections = scanner_.scan(frame, options);
        result.tracks = tracker_.update(result.detections, timestamp_ms);
        last_tracks_ = result.tracks;
        return result;
    }
    const auto plan = predictor_->plan(frame, last_tracks_, timestamp_ms);
    try {
    PredictiveFrameResult result;
    result.full_scan = plan.full_scan || plan.regions.empty();
    result.scene_changed = plan.scene_changed;
    if (result.full_scan) {
        result.detections = scanner_.scan(frame, options);
    } else {
        const int bpp = bytes_per_pixel(frame.format);
        for (const auto& region : plan.regions) {
            if (region.width <= 0 || region.height <= 0 || region.x < 0 || region.y < 0 ||
                region.x + region.width > frame.width || region.y + region.height > frame.height)
                continue;
            const auto* pixels = frame.data + static_cast<std::size_t>(region.y) * stride +
                                 static_cast<std::size_t>(region.x) * bpp;
            const Frame crop{pixels, region.width, region.height, stride, frame.format};
            auto found = scanner_.scan(crop, options);
            for (auto& code : found) {
                code.box.x = (region.x + code.box.x * region.width) / frame.width;
                code.box.y = (region.y + code.box.y * region.height) / frame.height;
                code.box.w = std::min(1.0 - code.box.x, code.box.w * region.width / frame.width);
                code.box.h = std::min(1.0 - code.box.y, code.box.h * region.height / frame.height);
                bool duplicate = false;
                for (const auto& prior : result.detections)
                    if (overlap_score(prior, code) >= 0.80) { duplicate = true; break; }
                if (!duplicate) result.detections.push_back(std::move(code));
            }
        }
        if (result.detections.empty() && !last_tracks_.empty()) {
            result.detections = scanner_.scan(frame, options);
            result.full_scan = true;
        }
        if (result.detections.size() > options.max_codes)
            result.detections.resize(options.max_codes);
    }
    result.tracks = tracker_.update(result.detections, timestamp_ms);
    last_tracks_ = result.tracks;
    return result;
    } catch (...) {
        predictor_->reset(); // il prossimo frame deve ripartire da una scansione piena
        throw;
    }
}

void PredictiveArSession::reset() {
    tracker_.reset();
    predictor_->reset();
    last_tracks_.clear();
    last_formats_.clear();
    last_max_codes_ = 0;
    last_thorough_photo_ = false;
    has_options_ = false;
}

} // namespace miraOCR
