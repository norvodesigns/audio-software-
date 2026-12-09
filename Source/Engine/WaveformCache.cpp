#include "WaveformCache.h"
#include "JobQueue.h"

namespace fermata
{

namespace
{
    constexpr juce::uint32 peakFileMagic = 0x314b5046; // "FPK1"

    struct Accumulator
    {
        float mn = 0, mx = 0;
        double squares = 0;
        juce::int64 count = 0;
        bool any = false;

        void add (float mnIn, float mxIn, double sq, juce::int64 n)
        {
            mn = any ? juce::jmin (mn, mnIn) : mnIn;
            mx = any ? juce::jmax (mx, mxIn) : mxIn;
            squares += sq;
            count += n;
            any = true;
        }

        PeakBin result() const
        {
            return { mn, mx, count > 0 ? static_cast<float> (std::sqrt (squares / static_cast<double> (count))) : 0.0f };
        }
    };
}

//==============================================================================
PeakPyramid::StoredBin PeakPyramid::pack (const PeakBin& b) noexcept
{
    auto toS16 = [] (float v) { return static_cast<juce::int16> (juce::jlimit (-32767, 32767, juce::roundToInt (v * 32767.0f))); };
    return { toS16 (b.min), toS16 (b.max), static_cast<juce::uint16> (juce::jlimit (0, 65535, juce::roundToInt (b.rms * 65535.0f))) };
}

PeakBin PeakPyramid::unpack (const StoredBin& b) noexcept
{
    return { b.min / 32767.0f, b.max / 32767.0f, b.rms / 65535.0f };
}

std::unique_ptr<PeakPyramid> PeakPyramid::build (const SourceReader& reader, std::atomic<float>* progress,
                                                 const std::atomic<bool>* shouldCancel)
{
    auto p = std::make_unique<PeakPyramid>();
    p->numChannels = reader.getNumChannels();
    p->length = reader.getLength();
    p->levels.resize (numLevels);

    const auto numBase = static_cast<size_t> ((p->length + baseSamplesPerBin - 1) / baseSamplesPerBin);
    for (int l = 0; l < numLevels; ++l)
    {
        size_t binSize = static_cast<size_t> (baseSamplesPerBin);
        for (int k = 0; k < l; ++k)
            binSize *= levelFactor;
        const auto count = (static_cast<size_t> (p->length) + binSize - 1) / binSize;
        p->levels[(size_t) l].assign ((size_t) p->numChannels, std::vector<StoredBin> (count));
    }

    constexpr int blockBins = 256;
    constexpr int blockSamples = blockBins * baseSamplesPerBin;
    juce::AudioBuffer<float> buffer (p->numChannels, blockSamples);

    // Level 0 from the audio, keeping exact sums for RMS of the higher levels.
    std::vector<std::vector<double>> squares ((size_t) p->numChannels, std::vector<double> (numBase));

    for (SampleTime pos = 0; pos < p->length; pos += blockSamples)
    {
        if (shouldCancel != nullptr && shouldCancel->load())
            return nullptr;

        const int n = static_cast<int> (juce::jmin<SampleTime> (blockSamples, p->length - pos));
        reader.read (buffer.getArrayOfWritePointers(), p->numChannels, pos, n);

        for (int ch = 0; ch < p->numChannels; ++ch)
        {
            const float* data = buffer.getReadPointer (ch);
            for (int start = 0; start < n; start += baseSamplesPerBin)
            {
                const int len = juce::jmin (baseSamplesPerBin, n - start);
                float mn = data[start], mx = data[start];
                double sq = 0;
                for (int i = start; i < start + len; ++i)
                {
                    mn = juce::jmin (mn, data[i]);
                    mx = juce::jmax (mx, data[i]);
                    sq += static_cast<double> (data[i]) * data[i];
                }
                const auto bin = static_cast<size_t> ((pos + start) / baseSamplesPerBin);
                p->levels[0][(size_t) ch][bin] = pack ({ mn, mx, static_cast<float> (std::sqrt (sq / len)) });
                squares[(size_t) ch][bin] = sq;
            }
        }

        if (progress != nullptr)
            progress->store (static_cast<float> (pos + n) / static_cast<float> (juce::jmax<SampleTime> (1, p->length)));
    }

    // Higher levels from level 0's exact values.
    for (int l = 1; l < numLevels; ++l)
    {
        size_t factor = 1;
        for (int k = 0; k < l; ++k)
            factor *= levelFactor;

        for (int ch = 0; ch < p->numChannels; ++ch)
        {
            auto& dst = p->levels[(size_t) l][(size_t) ch];
            const auto& base = p->levels[0][(size_t) ch];
            for (size_t i = 0; i < dst.size(); ++i)
            {
                Accumulator acc;
                const auto from = i * factor, to = juce::jmin (base.size(), from + factor);
                for (size_t b = from; b < to; ++b)
                {
                    const auto u = unpack (base[b]);
                    const auto samplesInBin = juce::jmin<SampleTime> (baseSamplesPerBin, p->length - static_cast<SampleTime> (b) * baseSamplesPerBin);
                    acc.add (u.min, u.max, squares[(size_t) ch][b], samplesInBin);
                }
                dst[i] = pack (acc.result());
            }
        }
    }

    if (progress != nullptr)
        progress->store (1.0f);

    return p;
}

void PeakPyramid::getBins (int channel, SampleTime startSample, double samplesPerBin, int numBins, PeakBin* out) const
{
    channel = juce::jlimit (0, juce::jmax (0, numChannels - 1), channel);

    int level = 0;
    double levelSize = baseSamplesPerBin;
    while (level + 1 < numLevels && levelSize * levelFactor <= samplesPerBin)
    {
        ++level;
        levelSize *= levelFactor;
    }

    const auto& bins = levels[(size_t) level][(size_t) channel];

    for (int i = 0; i < numBins; ++i)
    {
        const double a = static_cast<double> (startSample) + i * samplesPerBin;
        const double b = a + samplesPerBin;
        auto first = static_cast<juce::int64> (std::floor (a / levelSize));
        auto last = static_cast<juce::int64> (std::ceil (b / levelSize));
        first = juce::jmax<juce::int64> (0, first);
        last = juce::jmin<juce::int64> (static_cast<juce::int64> (bins.size()), juce::jmax (last, first + 1));

        Accumulator acc;
        for (auto k = first; k < last; ++k)
        {
            const auto u = unpack (bins[(size_t) k]);
            acc.add (u.min, u.max, static_cast<double> (u.rms) * u.rms, 1);
        }
        out[i] = acc.any ? acc.result() : PeakBin {};
    }
}

bool PeakPyramid::saveTo (const juce::File& cacheFile, const juce::File& audioFile) const
{
    if (! ensureDirectory (cacheFile.getParentDirectory()))
        return false;
    juce::TemporaryFile temp (cacheFile);

    {
        juce::FileOutputStream out (temp.getFile());
        if (out.failedToOpen())
            return false;

        out.writeInt (static_cast<int> (peakFileMagic));
        out.writeInt (numChannels);
        out.writeInt64 (length);
        out.writeInt64 (audioFile.getSize());
        out.writeInt64 (audioFile.getLastModificationTime().toMilliseconds());

        for (auto& level : levels)
            for (auto& channelBins : level)
            {
                out.writeInt64 (static_cast<juce::int64> (channelBins.size()));
                out.write (channelBins.data(), channelBins.size() * sizeof (StoredBin));
            }

        if (out.getStatus().failed())
            return false;
    }

    return temp.overwriteTargetFileWithTemporary();
}

std::unique_ptr<PeakPyramid> PeakPyramid::loadFrom (const juce::File& cacheFile, const juce::File& audioFile)
{
    juce::FileInputStream in (cacheFile);
    if (in.failedToOpen())
        return nullptr;

    if (static_cast<juce::uint32> (in.readInt()) != peakFileMagic)
        return nullptr;

    auto p = std::make_unique<PeakPyramid>();
    p->numChannels = in.readInt();
    p->length = in.readInt64();

    if (in.readInt64() != audioFile.getSize() || in.readInt64() != audioFile.getLastModificationTime().toMilliseconds())
        return nullptr; // audio changed since the cache was written

    if (p->numChannels <= 0 || p->numChannels > 64 || p->length < 0)
        return nullptr;

    p->levels.resize (numLevels);
    for (auto& level : p->levels)
    {
        level.resize ((size_t) p->numChannels);
        for (auto& channelBins : level)
        {
            const auto count = in.readInt64();
            if (count < 0 || count > (p->length / baseSamplesPerBin) + 2)
                return nullptr;
            channelBins.resize ((size_t) count);
            const auto bytes = static_cast<int> (count * static_cast<juce::int64> (sizeof (StoredBin)));
            if (in.read (channelBins.data(), bytes) != bytes)
                return nullptr;
        }
    }
    return p;
}

//==============================================================================
WaveformCache::WaveformCache (SourceManager& s) : sources (s) {}

WaveformCache::~WaveformCache()
{
    cancelled->store (true);
    pool.removeAllJobs (true, 10000);
}

void WaveformCache::setSession (const Session* s)
{
    session = s;
    entries.clear();
}

void WaveformCache::invalidate (Uid source)
{
    entries.erase (source);
}

bool WaveformCache::isReady (Uid source)
{
    if (session == nullptr)
        return false;

    const auto path = session->findSource (source)[ids::file].toString();
    auto& e = entries[source];

    if (e.path != path)
        e = Entry { nullptr, false, path };

    if (e.pyramid != nullptr)
        return true;

    if (! e.building && path.isNotEmpty())
        startBuild (source, path);

    return false;
}

void WaveformCache::startBuild (Uid source, const juce::String& path)
{
    auto reader = sources.getReader (source);
    if (reader == nullptr || session == nullptr)
        return;

    entries[source].building = true;

    const auto audioFile = reader->getFile();
    const auto cacheFile = session->getPeaksFolder().getChildFile (audioFile.getFileName() + ".fpk");
    const bool canCache = session->getFile() != juce::File();
    auto cancelFlag = cancelled;

    pool.addJob ([this, source, path, reader, audioFile, cacheFile, canCache, cancelFlag]
    {
        std::shared_ptr<PeakPyramid> pyramid;

        if (canCache)
            pyramid = PeakPyramid::loadFrom (cacheFile, audioFile);

        if (pyramid == nullptr)
        {
            pyramid = PeakPyramid::build (*reader, nullptr, cancelFlag.get());
            if (pyramid != nullptr && canCache)
                pyramid->saveTo (cacheFile, audioFile);
        }

        if (cancelFlag->load())
            return;

        juce::MessageManager::callAsync ([this, source, path, pyramid, cancelFlag]
        {
            if (cancelFlag->load())
                return;

            auto& e = entries[source];
            if (e.path == path)
            {
                e.pyramid = pyramid;
                e.building = false;
                sendChangeMessage();
            }
        });
    });
}

bool WaveformCache::getBins (Uid source, int channel, SampleTime startSample, double samplesPerBin, int numBins, PeakBin* out)
{
    if (numBins <= 0 || samplesPerBin <= 0)
        return false;

    if (samplesPerBin < PeakPyramid::baseSamplesPerBin)
    {
        // Sample-level zoom: read the audio itself.
        auto reader = sources.getReader (source);
        if (reader == nullptr)
            return false;

        const auto total = static_cast<int> (std::ceil (samplesPerBin * numBins)) + 1;
        scratch.setSize (juce::jmax (1, reader->getNumChannels()), total, false, false, true);
        reader->read (scratch.getArrayOfWritePointers(), scratch.getNumChannels(), startSample, total);
        const auto* data = scratch.getReadPointer (juce::jlimit (0, scratch.getNumChannels() - 1, channel));

        for (int i = 0; i < numBins; ++i)
        {
            const int a = static_cast<int> (i * samplesPerBin);
            const int b = juce::jmax (a + 1, static_cast<int> ((i + 1) * samplesPerBin));
            Accumulator acc;
            for (int k = a; k < juce::jmin (b, total); ++k)
                acc.add (data[k], data[k], static_cast<double> (data[k]) * data[k], 1);
            out[i] = acc.result();
        }
        return true;
    }

    if (! isReady (source))
        return false;

    entries[source].pyramid->getBins (channel, startSample, samplesPerBin, numBins, out);
    return true;
}

//==============================================================================
LivePeaks::LivePeaks (int channels) : numChannels (juce::jmax (1, channels))
{
    for (int ch = 0; ch < numChannels; ++ch)
    {
        auto arr = std::make_unique<std::atomic<PeakBin*>[]> ((size_t) maxChunks);
        for (int i = 0; i < maxChunks; ++i)
            arr[(size_t) i].store (nullptr);
        chunks.push_back (std::move (arr));
    }
    pending.resize ((size_t) numChannels);
    pendingSquares.resize ((size_t) numChannels);
}

LivePeaks::~LivePeaks()
{
    for (auto& arr : chunks)
        for (int i = 0; i < maxChunks; ++i)
            delete[] arr[(size_t) i].load();
}

PeakBin* LivePeaks::binAt (int channel, int bin) const noexcept
{
    const int chunk = bin / chunkBins;
    if (chunk >= maxChunks)
        return nullptr;
    auto* base = chunks[(size_t) channel][(size_t) chunk].load (std::memory_order_acquire);
    return base != nullptr ? base + (bin % chunkBins) : nullptr;
}

int LivePeaks::read (int channel, int firstBin, int count, PeakBin* out) const noexcept
{
    channel = juce::jlimit (0, numChannels - 1, channel);
    const int available = getNumBins();
    int copied = 0;
    for (int i = firstBin; i < juce::jmin (available, firstBin + count); ++i)
        if (auto* b = binAt (channel, i))
            out[copied++] = *b;
    return copied;
}

void LivePeaks::reset (int, double, juce::int64)
{
    pendingCount = 0;
    std::fill (pending.begin(), pending.end(), PeakBin {});
    std::fill (pendingSquares.begin(), pendingSquares.end(), 0.0);
}

void LivePeaks::addBlock (juce::int64, const juce::AudioBuffer<float>& data, int startOffset, int numSamples)
{
    const int chans = juce::jmin (numChannels, data.getNumChannels());

    for (int i = 0; i < numSamples; ++i)
    {
        for (int ch = 0; ch < chans; ++ch)
        {
            const float v = data.getSample (ch, startOffset + i);
            auto& p = pending[(size_t) ch];
            p.min = pendingCount == 0 ? v : juce::jmin (p.min, v);
            p.max = pendingCount == 0 ? v : juce::jmax (p.max, v);
            pendingSquares[(size_t) ch] += static_cast<double> (v) * v;
        }

        if (++pendingCount == samplesPerBin)
        {
            const int bin = published.load (std::memory_order_relaxed);
            const int chunk = bin / chunkBins;
            if (chunk >= maxChunks)
                return;

            for (int ch = 0; ch < numChannels; ++ch)
            {
                auto& slot = chunks[(size_t) ch][(size_t) chunk];
                if (slot.load (std::memory_order_relaxed) == nullptr)
                    slot.store (new PeakBin[(size_t) chunkBins], std::memory_order_release);

                auto bin_ = pending[(size_t) ch];
                bin_.rms = static_cast<float> (std::sqrt (pendingSquares[(size_t) ch] / samplesPerBin));
                *binAt (ch, bin) = bin_;
                pendingSquares[(size_t) ch] = 0.0;
            }

            published.store (bin + 1, std::memory_order_release);
            pendingCount = 0;
        }
    }
}

} // namespace fermata
