// Shared byte-exact audio decoding and waveform construction. Mobile imports
// deliberately use these helpers without running beat or key analysis.
#include "TrackData.h"
#include "AnalysisInternal.h"
#include "../../third_party/miniaudio.h"
#include <QCryptographicHash>
#include <QFile>
#include <QtEndian>
#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>

namespace gvt::detail {

QString decodedAudioHash(const std::vector<float>& pcm, const WorkProgress& progress)
{
    static_assert(sizeof(float) == 4);
    // MP3 tag/gapless metadata can change how much end-padding the decoder
    // flushes. Ignore only terminal stereo frames of digital silence/subnormal
    // filter residue (below float's minimum normal magnitude). Never trim the
    // front, normal-valued audio, or interior silence: their timing is authored.
    size_t samples = pcm.size();
    while (samples >= 2 &&
           std::abs(pcm[samples - 1]) < std::numeric_limits<float>::min() &&
           std::abs(pcm[samples - 2]) < std::numeric_limits<float>::min()) {
        samples -= 2;
        if (progress && samples % 262144 == 0) progress(0.0);
    }
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(QByteArrayView("gravitino-pcm-v1/f32le/48000/stereo/no-terminal-digital-padding"));
    constexpr size_t chunk = 262144;
    for (size_t start = 0; start < samples; start += chunk) {
        if (progress) progress(double(start) / samples);
        const size_t count = std::min(chunk, samples - start);
        if constexpr (std::endian::native == std::endian::little) {
            hash.addData(QByteArrayView(reinterpret_cast<const char*>(pcm.data() + start),
                                       qsizetype(count * sizeof(float))));
        } else {
            std::vector<quint32> little(count);
            for (size_t i = 0; i < count; ++i)
                little[i] = qToLittleEndian(std::bit_cast<quint32>(pcm[start + i]));
            hash.addData(QByteArrayView(reinterpret_cast<const char*>(little.data()),
                                       qsizetype(count * sizeof(quint32))));
        }
    }
    if (progress) progress(1.0);
    return QStringLiteral("gvpcm1:") + QString::fromLatin1(hash.result().toHex());
}

QString assetFileHash(const QString& path, const WorkProgress& progress)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    while (!file.atEnd()) {
        const QByteArray bytes = file.read(1 << 20);
        if (bytes.isEmpty() && file.error() != QFileDevice::NoError) return {};
        hash.addData(bytes);
        if (progress) progress(double(file.pos()) / std::max<qint64>(1, file.size()));
    }
    return QString::fromLatin1(hash.result().toHex());
}

bool decodeAudioStereo48k(const QString& path, std::vector<float>& pcmOut,
                          QString* error, const WorkProgress& progress,
                          int64_t maximumFrames)
{
    pcmOut.clear();
    if (maximumFrames > 0) pcmOut.reserve(size_t(maximumFrames) * 2);
    QFile source(path);
    if (!source.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("cannot open/decode: %1").arg(path);
        return false;
    }
    ma_decoder_config cfg = ma_decoder_config_init(ma_format_f32, 2, (ma_uint32)kSampleRate);
    ma_decoder dec;
    const auto read = [](ma_decoder* decoder, void* output, size_t bytes,
                         size_t* bytesRead) -> ma_result {
        const qint64 count = static_cast<QFile*>(decoder->pUserData)->read(
            static_cast<char*>(output), static_cast<qint64>(bytes));
        if (bytesRead) *bytesRead = count > 0 ? static_cast<size_t>(count) : 0;
        return count < 0 ? MA_IO_ERROR : count == 0 ? MA_AT_END : MA_SUCCESS;
    };
    const auto seek = [](ma_decoder* decoder, ma_int64 offset,
                         ma_seek_origin origin) -> ma_result {
        auto* file = static_cast<QFile*>(decoder->pUserData);
        const qint64 base = origin == ma_seek_origin_start ? 0
            : origin == ma_seek_origin_end ? file->size() : file->pos();
        return file->seek(base + offset) ? MA_SUCCESS : MA_BAD_SEEK;
    };
    if (ma_decoder_init(read, seek, &source, &cfg, &dec) != MA_SUCCESS) {
        if (error) *error = QStringLiteral("cannot open/decode: %1").arg(path);
        return false;
    }
    struct Cleanup {
        ma_decoder* decoder;
        ~Cleanup() { ma_decoder_uninit(decoder); }
    } cleanup{&dec};
    // The native MP3 length query can decode the ENTIRE file a second time.
    // Measure actual compressed-file read position instead; buffered read-ahead
    // makes this an approximation, capped until decode really reaches EOF.
    const qint64 length = source.size();
    double completed = 0;
    if (progress) progress(0.0);
    constexpr ma_uint64 kChunkFrames = 1 << 16;
    std::vector<float> buf((size_t)kChunkFrames * 2);
    for (;;) {
        ma_uint64 read = 0;
        const ma_result res = ma_decoder_read_pcm_frames(&dec, buf.data(), kChunkFrames, &read);
        if (maximumFrames > 0 && pcmOut.size() / 2 + read > size_t(maximumFrames)) {
            pcmOut.clear();
            if (error) *error = QStringLiteral("Audio exceeds this device's memory limit.");
            return false;
        }
        if (read > 0)
            pcmOut.insert(pcmOut.end(), buf.data(), buf.data() + read * 2);
        if (progress) {
            completed = std::max(completed, length > 0
                ? std::clamp(double(source.pos()) / length, 0.0, .99) : 0.0);
            progress(completed);
        }
        if (res != MA_SUCCESS || read < kChunkFrames) break;
    }
    if (pcmOut.empty()) {
        if (error) *error = QStringLiteral("no audio frames in: %1").arg(path);
        return false;
    }
    if (progress) progress(1.0);
    return true;
}

std::vector<float> computeOverviewPeaks(const std::vector<float>& stereoPcm,
                                      const WorkProgress& progress)
{
    constexpr int kBin = 512; // frames per bin
    const int64_t frames = (int64_t)stereoPcm.size() / 2;
    std::vector<float> peaks;
    peaks.reserve((size_t)(frames / kBin + 1));
    for (int64_t start = 0; start < frames; start += kBin) {
        if (progress && start % 65536 == 0) progress(double(start) / frames);
        const int64_t end = std::min<int64_t>(frames, start + kBin);
        float mx = 0.0f;
        for (int64_t i = start; i < end; ++i) {
            const float m = std::fabs(0.5f * (stereoPcm[(size_t)(2 * i)] +
                                              stereoPcm[(size_t)(2 * i + 1)]));
            if (m > mx) mx = m;
        }
        peaks.push_back(std::min(1.0f, mx));
    }
    if (progress) progress(1.0);
    return peaks;
}

void computeBandOverviews(const std::vector<float>& stereoPcm,
                          std::vector<float>& low,
                          std::vector<float>& mid,
                          std::vector<float>& high, const WorkProgress& progress)
{
    constexpr int kBin = 512; // frames per bin — must match computeOverviewPeaks
    const int64_t frames = (int64_t)stereoPcm.size() / 2;
    const size_t nBins = (size_t)((frames + kBin - 1) / kBin);
    low.assign(nBins, 0.0f);
    mid.assign(nBins, 0.0f);
    high.assign(nBins, 0.0f);
    if (nBins == 0) return;

    // Two independent one-pole lowpasses; bands by difference:
    //   low = lp200, mid = lp2000 - lp200, high = mono - lp2000.
    constexpr float kTwoPi = 6.28318530717958647692f;
    const float aLo = 1.0f - std::exp(-kTwoPi * 200.0f  / (float)kSampleRate);
    const float aHi = 1.0f - std::exp(-kTwoPi * 2000.0f / (float)kSampleRate);
    float lp200 = 0.0f, lp2000 = 0.0f;

    for (int64_t i = 0; i < frames; ++i) {
        if (progress && i % 65536 == 0) progress(double(i) / frames);
        const float m = 0.5f * (stereoPcm[(size_t)(2 * i)] +
                                stereoPcm[(size_t)(2 * i + 1)]);
        lp200  += aLo * (m - lp200);
        lp2000 += aHi * (m - lp2000);
        const size_t b = (size_t)(i / kBin);
        const float lo = std::fabs(lp200);
        const float md = std::fabs(lp2000 - lp200);
        const float hi = std::fabs(m - lp2000);
        if (lo > low[b])  low[b]  = lo;
        if (md > mid[b])  mid[b]  = md;
        if (hi > high[b]) high[b] = hi;
    }

    // Normalize all three bands by the same global max so relative band
    // balance is preserved. Silent track -> gmax ~0 -> vectors stay all-zero.
    float gmax = 0.0f;
    for (const auto* v : {&low, &mid, &high})
        for (float x : *v)
            if (x > gmax) gmax = x;
    if (gmax <= 1e-9f) return;
    const float inv = 1.0f / gmax;
    for (auto* v : {&low, &mid, &high})
        for (float& x : *v)
            x = std::min(1.0f, x * inv);
}

std::vector<float> monoMixdown(const std::vector<float>& stereoPcm)
{
    const int64_t frames = (int64_t)stereoPcm.size() / 2;
    std::vector<float> mono((size_t)frames);
    for (int64_t i = 0; i < frames; ++i)
        mono[(size_t)i] = 0.5f * (stereoPcm[(size_t)(2 * i)] + stereoPcm[(size_t)(2 * i + 1)]);
    return mono;
}

} // namespace gvt::detail
