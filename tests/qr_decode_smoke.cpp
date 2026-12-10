#include "internal/qr_decode.hpp"

#include <array>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

namespace {

// QR Model 2, versione 1, livello M, "OCRCPP-QR-TEST".
constexpr std::array<std::string_view,21> kRows = {
    "111111101100001111111",
    "100000101101101000001",
    "101110101111001011101",
    "101110100111001011101",
    "101110101110101011101",
    "100000100011101000001",
    "111111101010101111111",
    "000000000001100000000",
    "100111111110110010111",
    "010100001110111000001",
    "001110100110001110111",
    "001010011101011011000",
    "001111101100000100101",
    "000000001111101011111",
    "111111101100110001000",
    "100000101011101010110",
    "101110101011100010111",
    "101110101011110100000",
    "101110100110011010011",
    "100000100000011010010",
    "111111101101010101010"
};


// Matrici QR statiche, bit-packed 8:1, generate una volta fuori dal pacchetto.
constexpr std::string_view kPackedV10 =
    "fe757cf1916b3fc157e8ec8bfc906e99a3fc7f36cbb75084a4fdd1a5dbad0fa3fca1d2ec12e17d17e71107faaaaaaaaaaafe0130d9c6dc5e005e9e93bed075ed"
    "4e90a40b611e5d74b8f91311ab3cc2817e6cb7f27cd1a70b13725dbda60d247ae00a48662da3f904d6c165e038bb5bb55a7be22a6d797eb6f68ee90017a436cf"
    "2bf0bdc79e89ae94b715f191091263ee47f9cb792fee040cc8dd2edad49b7a829c0fa4cb391e241951081c6b1760b2ba44a39838ac230f6b74e3f38c2faa0bff"
    "3d11a584499b51c5ad4a4abe0a9a97447ed11eb19c71bea1fafd996be9fb57160a3ebf764ae71990298caea6cfc9179de286f0e23af9c7dd513d23eaa71bde71"
    "21f685e9ac42b1fc210889530546ddaf485ff7d1a8db6beeb2547b9564d619827599514354ee7949d7c5e492d36a4d8ff8eb7e981fcc9fc7009aa9bd73f486fb"
    "b56a2910d2d118969f98bfc17ad96df106a10e7f272d03f9947fa5dbfa0047c71140a4c67f96393acd6caa505c2d347b4591bbaad0f3efe37fedd68b6d6a4f6c"
    "82e91afcafe898b7056e1507d250ebfe675c54d7f31a00";
constexpr std::string_view kPackedV40 =
    "fe5a05f4c58cc80df2965314ae8524a24ffe75982a3fc172391708ed2803a70b0fbcc0fdc0ca8c549026fd506e925d6ac58804a44730cd74c12baacfec8042b9"
    "d48bb744154b38ee0650eef8609dc52aa4cf4cfa9bb60035dba5a05ffc59548fdf2965f94ae85fcfa4ffff5982c2ec172391448e2a046270b0c7cc0fd44f68c5"
    "c5026fd507faaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaafe0192eb712cfba71b398651a6095d168f643115cea1000f5f55bfb891ccf8883cef91d6abf9"
    "f5983fa24ff83100ed02fa62c666aaf94b258a5742925127ff3acc17bad786e3767b896b3a347a78219f815f9ab9d5b7ec8157e1892eb562cc027a2f9865ba60"
    "95d567f640215cea11553df55ae388fce18a83cfb11d6abd98d982b224ff82200ed02fa62caa186d94b258a5742927927ff3acc17bad786e3767b8eac3cbc7a7"
    "8219f815f8739d5b7ec8157e1892eb562cfb9b28f9865ba6095d5693640215cea11553df55ae3891c669c83cfb11d6abd9f7982b224ff82200ed02fa62c667a6"
    "e94b258a5742d25227ff3acc17bad786e3767b896e3e7c7a78219f815f9ab9d5b7ec8157e1892eb562cc027b3b9865ba6095c567f640215cea11553df55ae388"
    "fc618683cfb11d6ab5995982b224ff82200ed02fa62caa08a894b258a5742127127ff3acc17bad786e3767b8eac38e47a78219f811f8339d5b7ec8157e1892eb"
    "562cfbb73839865ba6095d56b3640215cea11553df55ae3891cc79c83cfb11d6abd9f3982b224ff82200ed02fa624663aaa94b258a5742d25327ff3acc17bad7"
    "86e3747b896c387c7a78219f815f9ab9d5b7ec8157e1892eb762dc037b0b9865ba6095c567f640215cea1155fdf55bfb80fcef9e83cff91d6abf995982fa24ff"
    "8fa046d02fc620aa046894b244a5742467127fc7acc17c6d6a6e372bb8eac2ae47a7ea19f816b8339d2b7ec812be1192eb712cfbb718398671a6095f16b36411"
    "15cea1155fdf55bfb891cdf9c83cff91d6abf9f3982fa24ff8fa00ed02ff2245630ea94b218a5742ee5327fdbacc1712d786e376db88ec7a7c7a7b219f81579a"
    "b9d277ec8103e1892eb532dcc36c0b98661a6095cf67f640d15cea1b553df55a4b80fcee1e83ce211d6ab51959836a24ff9f200ed02fb2209a03e894b218a574"
    "2ee7127fdbacc1712d786e374db8eac6ae4fa7b219f81178339d277ec8103e1892eb432cffb6c83d8661a6095ff6b3640d15cea1b553df55acb897cca1cc3ce2"
    "11d6aad1f39836a24ff9f200ed02ff2245a30ea94b218a5742ee5327fdbacc1712d786e376db88cc7a7c7a7b219f81579aa9d277ec8103e1892eb532dcc36c0b"
    "18661a6094cf67fe40d15cea1b553df55a4b80f4ee1ee3ce211d6ab5095d836a24ff9f200ed02fb2209203e8a4b218a5746eeb117fdbacc1712d786e374db8ec"
    "c6ae47a7b219f8517e339d277ec8103e1892eb432cfdb6c8318661a6094ff5b3640d15cea1b553df55acb8964ca1ca3ce211d6a2c0f39836a24ff97200ed02ff"
    "2245a30eaa4b218a574ee29327fdbacc1752d786e376db88ac7a7dfa7b219f8751faa1d277ec8163e1892eb532dcf36c0b18661a6094cf57fa40d15cea2b553d"
    "f5524b80ecee1ee3ce211d6ab4095f836a24ff8f200ed02bb2209a03e8a4b218a5746eab107fdbacc1712d786e374dd8eac6ae47a7b219f8517e339d277ec810"
    "3e1892ea433cffb6c8318661a6094ff5b3640d15cea1b55fdf552fb896ccf9ca3cef91d6a2f8f3983fa24ff9fa046d02fc6e45a3c6aa4b2c4a574ec69327f47a"
    "cc17c6d6a6e312b988ac6a7dfa7ea19f872bfaa1d2b7ec816be1192e8512dcf3710b18651a6094d157fa41115cea3155fdf552fa80ecefdee3cff91d6aaf895f"
    "83fa24ff8fa00ed02b62209b0118a4b2d0a5746e2b107f77acc17fad786e3765d8eac39e47a7d219f850fe339d137ec8157e1892ea663cfff5d8318649a6094e"
    "85b3642315cea21553df5526b8968c1dca1cf711d6a380f39839224ff92200ed02fe6e45b331aa7b2d0a574ea29327f77acc1f3ad786e3125988ac21fdfa7d21"
    "9f876bfaa1d137ec8737e1892e8452dcff558b10649a6094cb57fa42315ce901553df5536a80e8e1dee5cf711d6ab0095f839224fe0a200ed02b62205b0118a5"
    "b2d0a5746e2b107f77acc17fad786e3765d8aac39e4627d219f850ffb39d127ec8157e1892ea663ceff5d8310649a60b4e8573682315cea21553df5526b8968c"
    "1dca3cf711d62380939a39424ff92200ed02fe6e41b331aa4b2d0a578ea2b326f77acc1f3ad786e312598aac21fdea7d219fe76bfaa1d137ec8737e1892e8452"
    "dcff558b14649a6084cb57fa42315ce901553df5536a8068e1dee3cf711d7ab0095f839224fe0a200ed02b62201b0118a7b2d0a5746e2b107f74acc17fad786e"
    "3765d88ac39e47a7d219fa50ffb38512fec8157e1892ea663ceff5d8318649a60b4e85736823d5cea21553df4526b8968c3dca3cf711d62380939e39624ff922"
    "00ed0efe6e41b311aa4b2d0a578ea2b325f77acc1f3ad786e7125988ac21fdea7d219fe76bfaa1d137ec8737e1892c8452deff518b14649a6084cb57fa42315c"
    "e90155fdf553fa8168efdee3cff91d7abf895f83fa24fe0fa046d02b46201b0458a7b2c4a574646b107fc4acc1746d6a6e176bd88ac6be47a7aa19fa52bfb385"
    "6afec812be1192fa513ceff718318671a60b4d15736811d5cea3155fdf452fb8968dfdea3cef91d623f8939e3fe24ff8fa00ed0ef36e41b05daa4b238a578e82"
    "b325f8bacc1f52d786e712f988ad77edea7f619fe70ffaa1d057ec8763e1892c8622defff08b14659a6084c757fa41915ce90b553df553ca8168af5ee3ceb71d"
    "7aa3895f83e224fe17200ed02b76201b05daa7b23aa574642b107f88acc9792d786e170dd88ad77ec7a7f619fa50ffb38504fece147e1892fa723cefff08b18e"
    "59e60b4e55736815d5cda38563df453538968af5ea3ceb31d62320939e3c624e78ea00ed0ef36e81b05daa4823aa578ec2b325f8bbcc1f5e5f86e712f9e8ad77"
    "edebff799fe74ffb21d8576c876381892c8622defff08b14a5966184d7573a49919ce90b653df553ca9168af5ee38eb11cfab3893f83e244fe17390ed02b7620"
    "1b05daa7b23ba574642b307c88acc9792d786e170ddc8ad77ec7bff7199a52ffb3851cfece147e3892fa723eefff08b18a59262b4e55736815d5cda38563df45"
    "3538968af5ea3ceb11ce23a0939e38624e78ea00ed0ef36e41b05daa49238a5f8e82b325fab9cc1f5e5f86e710f9c8ad77edeaff619fe72ffb21c8566c876381"
    "892c8722cefff08b1465966184e7573a4d919ce90b653dfd534a8968af5ee38eb11cfabb893f85e264fe17390ed82bb6241b05daa7b23ba574682b307d88acc9"
    "792d7868176ddc8ad77ec7bff7199a52ffb3851cfece147e3890fa623cefff08b18a59262b4e55736815d5cda3856fdec52fb8968afdea3cef91ce23f8939e3f"
    "e24e78fa047d0efc6e41b0c5aa49244a5f8ec6b325fc79cc1f465ebec716b9c8ad6bedeafea19fe72bfb21cab66c876b81150c8512ceffd18b1465166187f157"
    "3a4f119ce93165fdfd52fa8968afdea38ef91cfa3f893f85fa64fe0fb90fd82bea241b039aa7b29ba574a12b307dc0acc97b6d78e81725dc8ad71ec7bf83199a"
    "31ffb3854afece171e3890fa473ceffdb8b58a6b262b7c75736802d5cda115639ec536b8968b7dea3cbb11ce3ac0939e2b624e79a200cd0efe6e41b039aa4939"
    "8b5f821eb325ff39c41f7a5f8ec71259c8ad71ec6ae0a19fe11ffb21cdb66a871781810c8462ceffdb8b546a76a184c7573a4ce19fe923653bfd436a8968b7de"
    "a389b13cfa2d093f84d2657e0bb90ed827eaa41b039aa7b1ab8574e12b307dc0aec97b6d78e81125fc8ad71ec7bf13099a31ffb2054aff4e171e3890f9473cef"
    "fdb8b58a2b222b4c7573a802d5cda115639ec5b6b0968b7dea3cfd154e22c093fe2b626e79a200cd0e7e6641b039aa49398a1f8e1eb305ff39c41f7a5f8ec712"
    "5fc8ad71ec6af8a07fe31ffb21cdb66a871781810c8460ceffdb8b546e365184c7573a4ce19fe923653bfd4b6b8968b7dea3899104fa2d093f84d2657e13b90e"
    "d82feaa41b039aa7b38bb174e12b307dc0afc97f6d78e81725bc8ad71ec7bf1b179a31dfb2054aff4e111e3890f8471ceffdb8b58a2b222b4c6573a802d50da1"
    "156386c4b6a0968b7dea3cfb154e22c093fe2b620e79a200c10efe6a41b039aa49398a1f8e1ab305ff39c41f7a5f8847725bc8ad71ec6af8a07fe31ffb21cdb6"
    "6a871781818c8461ceffdb8b546c365184c6573a4ce19fe92365fbfd4bfa0968bfdea389f904fa2f893f84fa657e1fb946b82f46a41b045aa7b3c7b174ec6b30"
    "7dc4afc9346d6ab8172bbc8ad6bec7bf2b179a36bfb2052aff4e56be31acf8511cefff18b58a11222b4f1573a811d50da3156f86c4bfa0968afdea7cff954ea3"
    "f893fe2fe20e79fa00c00ef76a41b07daa693c8a1f4eeeb305feb9c41f5e5f884770bbc8ad43ec7afda07fe333fb21cbf66a87658181cc8621cefff88b546dd6"
    "5d84de573a4c519fe928653b9d4bc20968a25ea7882106e22d893f856a657e07390e982f72a41b07daa6b31bb070ee6b307dd8a7c9f52d78b8170fbc8ad43ec7"
    "bf73161c331fb20526f94e763e38a8f8601cefff88b54a15226b4de573a80dd60d92b56384ccbd20968a25ea7cf6152fa2d893fe30e38e606200c20af7ea41b0"
    "7daa693c8a3f8ee6b305fe89c41f5e5f884170fbc8ad43ec7afda06fc331fb204bee6b07658181cc8631cefff88b545dd555b4de573a8c5d9fa928652b9ccbd2"
    "0968a25ea7802004fa2d893fe56e651e07390a986f72a41b07daa6bf1bf278ee6b305dd8a7c9f52d7eb81709bc8ad43ec7b973579c331fb20526f94e763e22a8"
    "c8621cefff88b54815326b4de573a80dd60d92b56384ccbd20968a25ea7c760d4fa2d893fe30e38e606206c206f72a41b07daa693c860f8ee6b305fe89c71f5e"
    "5ea843709bc8ad43ec7afda667c331fb2049ee6b076581a1cd8621cefff88b545dd555b4de573a8d5d9f2928652b9ccbd20968a25ea7802004fa2d893fe4ee65"
    "3e07390a986f72a41b07daa6bf1bf278ee6b305d18a7c9f51f9eb93709bc8ad43ec7b973579c331fb20566f94e763622a898621cefff88b54815326b4de573a8"
    "0dd60d92b95784ecbfa0968afdea7c7f8d4fa2f893fe3fe38e60fa004226fc6a41b045aa693c460f8ec6b305f449c75fc6ffa84376bbc8ad6bec7afaa667c32b"
    "fb204aae6b676b9051cd8511ceffd18b545f1155b4d1573a8d1d9f29316bab9ecbfa0968afdea7e0fa047a3f893fe5fe65260fbdd2996faaa41b091aa6af33f2"
    "78e6eb305dc4a7c9ff1ee8b8b707bc8ad61ec7a91a57fc36dfb2056af94e750104a8d8541cefff18b5400d32774c8573a81fd60d9028fe04acbea0968b3dea7e"
    "792d55a38893ff25638e60be80";

std::vector<std::uint8_t> unpack_fixture(std::string_view packed, int side) {
    auto hex = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        throw std::runtime_error("fixture QR con cifra esadecimale errata");
    };
    if (packed.size() != static_cast<size_t>(((side*side+7)/8)*2))
        throw std::runtime_error("fixture QR con lunghezza errata");
    std::vector<std::uint8_t> modules;
    modules.reserve(static_cast<size_t>(side)*side);
    for (size_t i = 0; i < packed.size() && modules.size() < static_cast<size_t>(side)*side; i += 2) {
        const auto byte = static_cast<std::uint8_t>((hex(packed[i]) << 4) | hex(packed[i+1]));
        for (int bit = 7; bit >= 0 && modules.size() < static_cast<size_t>(side)*side; --bit)
            modules.push_back((byte >> bit) & 1u);
    }
    return modules;
}

std::vector<std::uint8_t> sample() {
    std::vector<std::uint8_t> bits;
    for (auto line : kRows) {
        if (line.size() != 21) throw std::runtime_error("larghezza fixture QR errata");
        for (char c : line) bits.push_back(c == '1');
    }
    return bits;
}

#ifndef MIRAOCR_QR_FIXTURE_ONLY
void require_decodes(const std::vector<std::uint8_t>& bits, const char* case_name) {
    miraOCR::detail::QrPayload payload;
    if (!miraOCR::detail::decode_qr_modules(bits, 21, payload) || payload.text != "OCRCPP-QR-TEST")
        throw std::runtime_error(std::string("decodifica QR fallita: ") + case_name + " = " + payload.text);
}
#endif

} // namespace

#ifndef MIRAOCR_QR_FIXTURE_ONLY
int main() {
    try {
        const auto matrix = sample();
        require_decodes(matrix, "integro");
        auto turned = miraOCR::detail::qr::rotate_clockwise(matrix, 21);
        require_decodes(turned, "ruotato");
        auto reflected = miraOCR::detail::qr::mirror_horizontal(matrix, 21);
        require_decodes(reflected, "riflesso");
        auto damaged = matrix;
        damaged[20*21+20] ^= 1u; // un modulo dati alterato: RS deve recuperarlo
        require_decodes(damaged, "danno di un modulo");
        damaged[16*21+20] ^= 1u;
        damaged[12*21+20] ^= 1u; // tre codeword distinti su QR v1-M (10 byte ECC)
        require_decodes(damaged, "tre codeword danneggiati");
        for (auto fixture : {std::pair<std::string_view, int>{kPackedV10, 57},
                             std::pair<std::string_view, int>{kPackedV40, 177}}) {
            const auto modules = unpack_fixture(fixture.first, fixture.second);
            miraOCR::detail::QrPayload payload;
            const std::string_view expected = fixture.second == 57 ? "qr-v10-Q-mi" : "qr-v40-H-data";
            if (!miraOCR::detail::decode_qr_modules(modules, fixture.second, payload) || payload.text != expected)
                throw std::runtime_error("fixture QR v10/v40 non decodificata");
        }
        for (int version = 1; version <= 40; ++version) {
            const int side = 4*version+17;
            const auto reserved = miraOCR::detail::qr::reserved_map(side,version);
            const int free_bits = static_cast<int>(std::count(reserved.begin(),reserved.end(),0));
            int total_bytes = -1;
            for (const auto& info : miraOCR::detail::qr::kBlocks[static_cast<size_t>(version)]) {
                const int bytes = info.group1*(info.data1+info.ecc)+info.group2*(info.data2+info.ecc);
                if (total_bytes == -1) total_bytes = bytes;
                if (bytes != total_bytes) throw std::runtime_error("totale blocchi QR incoerente fra livelli");
            }
            if (free_bits < total_bytes*8 || free_bits-total_bytes*8 > 7)
                throw std::runtime_error("mappa moduli QR incoerente con codeword");
        }
        if (miraOCR::detail::qr::alignment_centers(32,145) != std::vector<int>({6,34,60,86,112,138}) ||
            miraOCR::detail::qr::alignment_centers(40,177) != std::vector<int>({6,30,58,86,114,142,170}))
            throw std::runtime_error("centri allineamento QR grandi non validi");
        std::cout << "OK QR moduli: integro, rotazione, riflesso, RS, fixture v10/v40, geometria v1-v40\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
#endif
