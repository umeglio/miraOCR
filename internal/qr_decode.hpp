#pragma once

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
