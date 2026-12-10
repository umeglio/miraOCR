#include "miraOCR.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
using Socket = SOCKET;
constexpr Socket kInvalidSocket = INVALID_SOCKET;
static void close_socket(Socket socket) { closesocket(socket); }
#else
#include <arpa/inet.h>
#include <cerrno>
#include <csignal>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
using Socket = int;
constexpr Socket kInvalidSocket = -1;
static void close_socket(Socket socket) { close(socket); }
#endif

namespace {

constexpr std::uint16_t kPort = 8765;
constexpr std::size_t kMaxHeaderBytes = 16 * 1024;
constexpr std::size_t kMaxBodyBytes = 4 * 1024 * 1024;
constexpr std::size_t kMaxStaticBytes = 2 * 1024 * 1024;
constexpr int kMaxDimension = 2048;
constexpr std::size_t kMaxPixels = 1920u * 1920u;
constexpr std::size_t kMaxArSessions = 32;
constexpr auto kArSessionIdle = std::chrono::seconds(60);
std::filesystem::path g_web_dir;

struct HttpError : std::runtime_error {
    int status;
    HttpError(int status_code, const char* message)
        : std::runtime_error(message), status(status_code) {}
};

struct Request {
    std::string method;
    std::string target;
    std::unordered_map<std::string, std::string> headers;
    std::string body;
};

std::string trim(std::string_view value) {
    const auto first = value.find_first_not_of(" \t");
    if (first == std::string_view::npos) return {};
    const auto last = value.find_last_not_of(" \t");
    return std::string(value.substr(first, last - first + 1));
}

std::string lower(std::string value) {
    for (char& ch : value)
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    return value;
}

std::size_t parse_size(std::string_view value, std::size_t maximum) {
    std::size_t result = 0;
    const auto* begin = value.data();
    const auto* end = begin + value.size();
    const auto parsed = std::from_chars(begin, end, result);
    if (value.empty() || parsed.ec != std::errc{} || parsed.ptr != end || result > maximum)
        throw HttpError(400, "Valore numerico HTTP non valido");
    return result;
}

std::string json_escape(std::string_view input) {
    constexpr char hex[] = "0123456789abcdef";
    std::string out;
    out.reserve(input.size() + 8);
    for (std::size_t i = 0; i < input.size();) {
        const auto c = static_cast<unsigned char>(input[i]);
        if (c < 0x80) {
            if (c == '"' || c == '\\') {
                out.push_back('\\'); out.push_back(static_cast<char>(c));
            } else if (c == '\b') out += "\\b";
            else if (c == '\f') out += "\\f";
            else if (c == '\n') out += "\\n";
            else if (c == '\r') out += "\\r";
            else if (c == '\t') out += "\\t";
            else if (c < 0x20) {
                out += "\\u00";
                out.push_back(hex[c >> 4]); out.push_back(hex[c & 15]);
            } else out.push_back(static_cast<char>(c));
            ++i;
            continue;
        }

        // Mantiene UTF-8 valido; sequenze malformate diventano U+FFFD.
        int length = 0;
        if (c >= 0xc2 && c <= 0xdf) length = 2;
        else if (c >= 0xe0 && c <= 0xef) length = 3;
        else if (c >= 0xf0 && c <= 0xf4) length = 4;
        bool valid = length != 0 && i + static_cast<std::size_t>(length) <= input.size();
        if (valid) {
            for (int j = 1; j < length; ++j)
                valid = valid && (static_cast<unsigned char>(input[i + static_cast<std::size_t>(j)]) & 0xc0) == 0x80;
            if (valid && length == 3) {
                const auto next = static_cast<unsigned char>(input[i + 1]);
                valid = !((c == 0xe0 && next < 0xa0) || (c == 0xed && next >= 0xa0));
            }
            if (valid && length == 4) {
                const auto next = static_cast<unsigned char>(input[i + 1]);
                valid = !((c == 0xf0 && next < 0x90) || (c == 0xf4 && next >= 0x90));
            }
        }
        if (valid) { out.append(input.substr(i, static_cast<std::size_t>(length))); i += length; }
        else { out += "\\ufffd"; ++i; }
    }
    return out;
}

double finite_or_zero(double value) { return std::isfinite(value) ? value : 0.0; }

void append_codes_json(std::ostringstream& out, const std::vector<miraOCR::Code>& codes) {
    out << '[';
    bool first = true;
    for (const auto& code : codes) {
        if (!first) out << ',';
        first = false;
        out << "{\"format\":\"" << json_escape(code.format)
            << "\",\"text\":\"" << json_escape(code.text)
            << "\",\"x\":" << finite_or_zero(code.box.x)
            << ",\"y\":" << finite_or_zero(code.box.y)
            << ",\"w\":" << finite_or_zero(code.box.w)
            << ",\"h\":" << finite_or_zero(code.box.h)
            << ",\"confidence\":" << finite_or_zero(code.confidence)
            << ",\"stable\":" << (code.stable ? "true" : "false")
            << ",\"hits\":" << code.hits << '}';
    }
    out << ']';
}

std::string scan_json(int width, int height, const std::vector<miraOCR::Code>& codes,
                      const std::vector<miraOCR::Code>& detections, bool full_scan) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(9) << "{\"ok\":true,\"width\":" << width
        << ",\"height\":" << height << ",\"codes\":";
    append_codes_json(out, codes);
    out << ",\"detections\":";
    append_codes_json(out, detections);
    out << ",\"full_scan\":" << (full_scan ? "true" : "false") << '}';
    return out.str();
}

bool send_all(Socket socket, std::string_view bytes) {
    std::size_t offset = 0;
    while (offset < bytes.size()) {
        const auto remaining = std::min<std::size_t>(bytes.size() - offset,
                            static_cast<std::size_t>(std::numeric_limits<int>::max()));
#ifdef MSG_NOSIGNAL
        constexpr int send_flags = MSG_NOSIGNAL;
#else
        constexpr int send_flags = 0;
#endif
        const int sent = send(socket, bytes.data() + offset, static_cast<int>(remaining), send_flags);
        if (sent <= 0) return false;
        offset += static_cast<std::size_t>(sent);
    }
    return true;
}

const char* reason_phrase(int status) {
    switch (status) {
        case 200: return "OK";
        case 400: return "Bad Request";
        case 403: return "Forbidden";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 408: return "Request Timeout";
        case 411: return "Length Required";
        case 413: return "Content Too Large";
        case 415: return "Unsupported Media Type";
        case 417: return "Expectation Failed";
        case 422: return "Unprocessable Content";
        case 431: return "Request Header Fields Too Large";
        case 500: return "Internal Server Error";
        case 503: return "Service Unavailable";
        default: return "Error";
    }
}

void respond(Socket socket, int status, std::string_view type, std::string_view body) {
    std::ostringstream headers;
    headers << "HTTP/1.1 " << status << ' ' << reason_phrase(status) << "\r\n"
            << "Content-Type: " << type << "\r\n"
            << "Content-Length: " << body.size() << "\r\n"
            << "Cache-Control: no-store\r\n"
            << "X-Content-Type-Options: nosniff\r\n"
            << "Connection: close\r\n\r\n";
    send_all(socket, headers.str());
    send_all(socket, body);
}

void respond_error(Socket socket, int status, std::string_view message) {
    respond(socket, status, "application/json; charset=utf-8",
            "{\"ok\":false,\"error\":\"" + json_escape(message) + "\"}");
}

void set_socket_timeouts(Socket socket) {
#ifdef _WIN32
    const DWORD timeout_ms = 5000;
    setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO,
               reinterpret_cast<const char*>(&timeout_ms), sizeof(timeout_ms));
    setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO,
               reinterpret_cast<const char*>(&timeout_ms), sizeof(timeout_ms));
#else
    timeval timeout{5, 0};
    setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
#endif
}

Request read_request(Socket socket) {
    std::string buffer;
    buffer.reserve(4096);
    std::array<char, 4096> chunk{};
    std::size_t header_end = std::string::npos;
    while (header_end == std::string::npos) {
        const int count = recv(socket, chunk.data(), static_cast<int>(chunk.size()), 0);
        if (count <= 0) throw HttpError(408, "Richiesta HTTP incompleta o scaduta");
        buffer.append(chunk.data(), static_cast<std::size_t>(count));
        header_end = buffer.find("\r\n\r\n");
        if (header_end == std::string::npos && buffer.size() > kMaxHeaderBytes)
            throw HttpError(431, "Header HTTP troppo grandi");
    }
    if (header_end > kMaxHeaderBytes) throw HttpError(431, "Header HTTP troppo grandi");
    if (buffer.find('\0', 0) != std::string::npos && buffer.find('\0') < header_end)
        throw HttpError(400, "Header HTTP non validi");

    Request request;
    std::istringstream lines(buffer.substr(0, header_end));
    std::string line;
    if (!std::getline(lines, line)) throw HttpError(400, "Request line mancante");
    if (!line.empty() && line.back() == '\r') line.pop_back();
    const auto first_space = line.find(' ');
    const auto second_space = first_space == std::string::npos ? std::string::npos : line.find(' ', first_space + 1);
    if (first_space == std::string::npos || second_space == std::string::npos ||
        line.find(' ', second_space + 1) != std::string::npos)
        throw HttpError(400, "Request line non valida");
    request.method = line.substr(0, first_space);
    request.target = line.substr(first_space + 1, second_space - first_space - 1);
    const auto version = line.substr(second_space + 1);
    if ((version != "HTTP/1.1" && version != "HTTP/1.0") ||
        request.target.empty() || request.target[0] != '/' || request.target.size() > 2048)
        throw HttpError(400, "Target o versione HTTP non validi");

    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == ' ' || line[0] == '\t')
            throw HttpError(400, "Header HTTP non validi");
        const auto colon = line.find(':');
        if (colon == std::string::npos || colon == 0)
            throw HttpError(400, "Header HTTP non validi");
        const std::string key = lower(line.substr(0, colon));
        const std::string value = trim(std::string_view(line).substr(colon + 1));
        if (request.headers.find(key) != request.headers.end() &&
            (key == "content-length" || key == "host" || key == "transfer-encoding"))
            throw HttpError(400, "Header HTTP duplicati");
        request.headers[key] = value;
    }

    const auto host = request.headers.find("host");
    if (host == request.headers.end() ||
        (lower(host->second) != "127.0.0.1:8765" && lower(host->second) != "localhost:8765"))
        throw HttpError(403, "Host locale non consentito");
    const auto origin = request.headers.find("origin");
    if (origin != request.headers.end() &&
        origin->second != "http://127.0.0.1:8765" && origin->second != "http://localhost:8765")
        throw HttpError(403, "Origin non consentita");
    if (request.headers.find("transfer-encoding") != request.headers.end())
        throw HttpError(400, "Transfer-Encoding non supportato");
    if (request.headers.find("expect") != request.headers.end())
        throw HttpError(417, "Expect non supportato");

    const auto length_header = request.headers.find("content-length");
    if (request.method == "POST" && length_header == request.headers.end())
        throw HttpError(411, "Content-Length obbligatorio");
    const std::size_t length = length_header == request.headers.end()
        ? 0 : parse_size(length_header->second, kMaxBodyBytes);
    if (request.method == "GET" && length != 0)
        throw HttpError(400, "GET con body non supportato");
    if (buffer.size() > header_end + 4)
        request.body = buffer.substr(header_end + 4, length);
    while (request.body.size() < length) {
        const auto remaining = std::min<std::size_t>(chunk.size(), length - request.body.size());
        const int count = recv(socket, chunk.data(), static_cast<int>(remaining), 0);
        if (count <= 0) throw HttpError(408, "Body HTTP incompleto o scaduto");
        request.body.append(chunk.data(), static_cast<std::size_t>(count));
    }
    return request;
}

std::string read_asset(const char* filename) {
    const auto path = g_web_dir / filename;
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) throw HttpError(500, "Asset web non disponibile");
    const auto size = file.tellg();
    if (size < 0 || static_cast<std::uintmax_t>(size) > kMaxStaticBytes)
        throw HttpError(500, "Asset web non valido");
    std::string content(static_cast<std::size_t>(size), '\0');
    file.seekg(0);
    if (!content.empty() && !file.read(content.data(), static_cast<std::streamsize>(content.size())))
        throw HttpError(500, "Lettura asset web fallita");
    return content;
}

struct ScanQuery {
    int width = 0;
    int height = 0;
    bool ar = false;
    std::string session_id;
};

bool valid_session_id(std::string_view value) {
    if (value.size() != 36) return false;
    for (std::size_t i = 0; i < value.size(); ++i) {
        const char ch = value[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (ch != '-') return false;
        } else if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') ||
                     (ch >= 'A' && ch <= 'F'))) return false;
    }
    return true;
}

ScanQuery parse_scan_query(std::string_view target) {
    const auto question = target.find('?');
    if (target.substr(0, question) != "/scan" || question == std::string_view::npos)
        throw HttpError(404, "Endpoint non trovato");
    std::unordered_map<std::string, std::string> params;
    auto query = target.substr(question + 1);
    while (!query.empty()) {
        const auto amp = query.find('&');
        const auto part = query.substr(0, amp);
        const auto equal = part.find('=');
        if (equal == std::string_view::npos || equal == 0)
            throw HttpError(400, "Parametri scan non validi");
        std::string key(part.substr(0, equal));
        if (key != "width" && key != "height" && key != "mode" && key != "session_id")
            throw HttpError(400, "Parametro scan sconosciuto");
        if (!params.emplace(std::move(key), std::string(part.substr(equal + 1))).second)
            throw HttpError(400, "Parametro scan duplicato");
        if (amp == std::string_view::npos) break;
        query.remove_prefix(amp + 1);
    }
    if (params.count("width") != 1 || params.count("height") != 1 || params.count("mode") != 1)
        throw HttpError(400, "width, height e mode sono obbligatori");
    const auto width = parse_size(params.at("width"), kMaxDimension);
    const auto height = parse_size(params.at("height"), kMaxDimension);
    if (width == 0 || height == 0 || width * height > kMaxPixels)
        throw HttpError(413, "Dimensioni frame oltre il limite");
    const auto& mode = params.at("mode");
    if (mode != "single" && mode != "ar") throw HttpError(400, "Modalita scan non valida");
    const auto id = params.find("session_id");
    if (id != params.end() && !valid_session_id(id->second))
        throw HttpError(400, "session_id non valido");
    if (mode == "ar" && id == params.end())
        throw HttpError(400, "session_id obbligatorio per AR");
    return {static_cast<int>(width), static_cast<int>(height), mode == "ar",
            id == params.end() ? std::string{} : id->second};
}

class ArSessionStore {
    using Clock = std::chrono::steady_clock;
    struct Entry {
        miraOCR::PredictiveArSession session;
        Clock::time_point last_used;
        explicit Entry(Clock::time_point now) : last_used(now) {}
    };
    std::unordered_map<std::string, Entry> sessions_;

public:
    void expire() {
        const auto now = Clock::now();
        for (auto it = sessions_.begin(); it != sessions_.end();) {
            if (now - it->second.last_used >= kArSessionIdle) it = sessions_.erase(it);
            else ++it;
        }
    }

    miraOCR::PredictiveFrameResult process(const std::string& id, const miraOCR::Frame& frame,
                                          std::int64_t timestamp_ms, miraOCR::ScanOptions options) {
        auto it = sessions_.find(id);
        if (it == sessions_.end() && sessions_.size() >= kMaxArSessions)
            throw HttpError(503, "Troppe sessioni AR attive");
        const auto entry = sessions_.try_emplace(id, Clock::now()).first;
        try {
            auto result = entry->second.session.process(frame, timestamp_ms, options);
            entry->second.last_used = Clock::now();
            return result;
        } catch (...) {
            sessions_.erase(entry);
            throw;
        }
    }
};

void handle_request(Socket socket, const Request& request,
                    miraOCR::Scanner& scanner, ArSessionStore& ar_sessions) {
    ar_sessions.expire();
    if (request.method == "GET") {
        if (request.target == "/" || request.target == "/index.html")
            respond(socket, 200, "text/html; charset=utf-8", read_asset("index.html"));
        else if (request.target == "/app.js")
            respond(socket, 200, "text/javascript; charset=utf-8", read_asset("app.js"));
        else if (request.target == "/style.css")
            respond(socket, 200, "text/css; charset=utf-8", read_asset("style.css"));
        else throw HttpError(404, "Pagina non trovata");
        return;
    }
    if (request.method != "POST") throw HttpError(405, "Metodo HTTP non supportato");
    const auto query = parse_scan_query(request.target);
    const auto type = request.headers.find("content-type");
    if (type == request.headers.end() || lower(type->second.substr(0, type->second.find(';'))) != "application/octet-stream")
        throw HttpError(415, "Content-Type richiesto: application/octet-stream");
    if (request.body.size() != static_cast<std::size_t>(query.width) * static_cast<std::size_t>(query.height))
        throw HttpError(400, "Il body Gray8 non corrisponde a width*height");

    const miraOCR::Frame frame{reinterpret_cast<const std::uint8_t*>(request.body.data()),
                              query.width, query.height, query.width, miraOCR::PixelFormat::Gray8};
    miraOCR::ScanOptions options;
    options.engine = miraOCR::Engine::MultiFormat;
    options.mode = query.ar ? miraOCR::Mode::AugmentedReality : miraOCR::Mode::Single;
    options.max_codes = query.ar ? 12 : 1;
    std::vector<miraOCR::Code> codes;
    std::vector<miraOCR::Code> detections;
    bool full_scan = true;
    try {
        if (query.ar) {
            const auto timestamp_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count();
            auto result = ar_sessions.process(query.session_id, frame, timestamp_ms, options);
            codes = std::move(result.tracks);
            detections = std::move(result.detections);
            full_scan = result.full_scan;
        } else {
            codes = scanner.scan(frame, options);
            detections = codes;
        }
    } catch (const std::invalid_argument& error) {
        throw HttpError(422, error.what());
    } catch (const std::runtime_error& error) {
        throw HttpError(503, error.what());
    }
    respond(socket, 200, "application/json; charset=utf-8",
            scan_json(query.width, query.height, codes, detections, full_scan));
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 1 || !argv || !argv[0]) return 1;
    const auto executable_dir = std::filesystem::absolute(argv[0]).parent_path();
    const std::array<std::filesystem::path, 3> asset_dirs = {
        std::filesystem::current_path() / "web",
        executable_dir / "web",
        executable_dir.parent_path() / "web"
    };
    for (const auto& candidate : asset_dirs) {
        if (std::filesystem::is_regular_file(candidate / "index.html")) {
            g_web_dir = candidate;
            break;
        }
    }
    if (g_web_dir.empty()) {
        std::cerr << "Cartella web non trovata accanto all'eseguibile o nella directory corrente\n";
        return 1;
    }
#ifdef _WIN32
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        std::cerr << "WSAStartup fallito\n";
        return 1;
    }
#else
    std::signal(SIGPIPE, SIG_IGN);
#endif
    const Socket listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listener == kInvalidSocket) {
        std::cerr << "Impossibile creare il socket\n";
#ifdef _WIN32
        WSACleanup();
#endif
        return 1;
    }
    int reuse = 1;
#ifdef _WIN32
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));
#else
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
#endif
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(kPort);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(listener, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0 ||
        listen(listener, 8) != 0) {
        std::cerr << "Impossibile ascoltare su 127.0.0.1:" << kPort << " (porta occupata?)\n";
        close_socket(listener);
#ifdef _WIN32
        WSACleanup();
#endif
        return 1;
    }

    std::cout << "miraOCR web: http://127.0.0.1:" << kPort << "/  (Ctrl+C per fermare)\n";
    miraOCR::Scanner scanner;
    ArSessionStore ar_sessions;
    for (;;) {
        const Socket client = accept(listener, nullptr, nullptr);
        if (client == kInvalidSocket) continue;
        set_socket_timeouts(client);
        try {
            const auto request = read_request(client);
            handle_request(client, request, scanner, ar_sessions);
        } catch (const HttpError& error) {
            respond_error(client, error.status, error.what());
        } catch (const std::exception& error) {
            std::cerr << "Errore richiesta: " << error.what() << '\n';
            respond_error(client, 500, "Errore interno");
        }
        close_socket(client);
    }
}
