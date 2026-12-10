#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace miraOCR {

// I buffer appartengono al chiamante e devono restare validi per la durata di scan().
enum class PixelFormat { Gray8, RGB24, RGBA32 };
enum class Mode { Single, AugmentedReality };
enum class Engine { MultiFormat, NativeEan }; // entrambi implementati nel progetto

struct Frame {
    const std::uint8_t* data = nullptr;
    int width = 0;
    int height = 0;
    int stride = 0; // 0 = width * bytes_per_pixel(format)
    PixelFormat format = PixelFormat::Gray8;
};

struct Box {
    double x = 0.0; // coordinate normalizzate [0,1] rispetto al frame originale
    double y = 0.0;
    double w = 0.0;
    double h = 0.0;
};

struct Code {
    std::string format; // es. "ean_13", "upc_a", "qr_code", "code_128"
    std::string text;   // UTF-8; gli zeri iniziali vengono conservati
    Box box;
    double confidence = 1.0; // qualita' indicativa, non probabilita' calibrata
    bool stable = false;
    unsigned hits = 1;
};

struct ScanOptions {
    Mode mode = Mode::Single;
    Engine engine = Engine::MultiFormat;
    std::vector<std::string> formats; // vuoto = tutti; nomi canonici (v. UTILIZZO.md)
    unsigned max_codes = 16;
    bool thorough_photo = false; // fallback EAN/UPC fotografico dopo il percorso rapido
};

class Scanner {
public:
    // Lancia std::invalid_argument su frame o formati invalidi.
    std::vector<Code> scan(const Frame& frame, const ScanOptions& options = {}) const;
};

// Stabilizzazione dei rettangoli AR adattata dal REST VISION_SCAN di miraNET.
// Una istanza per flusso video; update() va chiamato con timestamp monotoni in ms.
class Tracker {
public:
    explicit Tracker(unsigned stable_hits = 2, std::int64_t ttl_ms = 1500);
    std::vector<Code> update(const std::vector<Code>& detections, std::int64_t timestamp_ms);
    void reset();

private:
    struct Track {
        Code code;
        std::int64_t last_seen_ms = 0;
    };
    std::vector<Track> tracks_;
    unsigned stable_hits_;
    std::int64_t ttl_ms_;
};

class ArSession {
public:
    explicit ArSession(unsigned stable_hits = 2, std::int64_t ttl_ms = 1500);
    std::vector<Code> process(const Frame& frame, std::int64_t timestamp_ms,
                              ScanOptions options = {});
    void reset();

private:
    Scanner scanner_;
    Tracker tracker_;
};

namespace detail { class FramePredictor; }

struct PredictiveFrameResult {
    std::vector<Code> detections; // decodifiche del frame corrente
    std::vector<Code> tracks;     // overlay stabilizzati, possono vivere fino al TTL
    bool full_scan = true;
    bool scene_changed = false;
};

// Una istanza per flusso video. Le ROI previste sono sempre rilette dai pixel
// del frame corrente; il refresh pieno recupera nuovi codici fuori dalle ROI.
class PredictiveArSession {
public:
    explicit PredictiveArSession(unsigned stable_hits = 2,
                                 std::int64_t ttl_ms = 1500,
                                 unsigned full_refresh_every = 8);
    ~PredictiveArSession();
    PredictiveArSession(PredictiveArSession&&) noexcept;
    PredictiveArSession& operator=(PredictiveArSession&&) noexcept;
    PredictiveArSession(const PredictiveArSession&) = delete;
    PredictiveArSession& operator=(const PredictiveArSession&) = delete;

    PredictiveFrameResult process(const Frame& frame, std::int64_t timestamp_ms,
                                  ScanOptions options = {});
    void reset();

private:
    Scanner scanner_;
    Tracker tracker_;
    std::unique_ptr<detail::FramePredictor> predictor_;
    std::vector<Code> last_tracks_;
    std::vector<std::string> last_formats_;
    Engine last_engine_ = Engine::MultiFormat;
    unsigned last_max_codes_ = 0;
    bool last_thorough_photo_ = false;
    bool has_options_ = false;
};

} // namespace miraOCR
