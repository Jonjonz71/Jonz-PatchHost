#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <vector>
#include <algorithm>

struct MidiCaptureEngine {
    static constexpr int kFifoCapacity = 32768;
    static constexpr int kTicksPerQuarterNote = 960;

    enum RawKind : uint8_t {
        KindMidi = 0,
        KindTempo = 1
    };

    struct CapturedRawEvent {
        double ppq = 0.0;
        double bpm = 120.0;
        int64_t samplePos = 0;
        uint32_t takeId = 0;
        uint8_t data[3] = { 0, 0, 0 };
        uint8_t size = 0;
        uint8_t kind = KindMidi;
    };

    struct StoredEvent {
        double ppq = 0.0;
        uint8_t data[3] = { 0, 0, 0 };
        uint8_t size = 0;
        uint64_t seq = 0;
    };

    struct TempoPoint {
        double ppq = 0.0;
        double bpm = 120.0;
    };

    struct PreviewEvent {
        double timeSec = 0.0;
        uint8_t data[3] = { 0, 0, 0 };
        uint8_t size = 0;
    };

    struct PreviewSlot {
        std::vector<PreviewEvent> events;
        double durationSec = 0.0;
    };

    // Lock-free FIFO (audio thread producer -> message thread consumer)
    juce::AbstractFifo fifo { kFifoCapacity };
    std::vector<CapturedRawEvent> fifoStorage { (size_t) kFifoCapacity };

    // Cross-thread atomics
    std::atomic<bool> recording { false };
    std::atomic<bool> resetClockOnNextBlock { false };
    std::atomic<bool> overflowed { false };
    std::atomic<bool> sawLoopJump { false };
    std::atomic<uint32_t> activeTakeId { 0 };
    std::atomic<double> latestTakePpq { 0.0 };
    std::atomic<double> latestBpm { 120.0 };

    // Packed preview command: (seq << 3) | ((slot & 3) << 1) | (isStart ? 1 : 0)
    std::atomic<uint64_t> previewCmd { 0 };
    std::atomic<bool> previewPlayingAtomic { false };

    // Preview slots (message thread writes inactive slot, audio thread reads published slot)
    std::array<PreviewSlot, 4> previewSlots {};
    int nextPreviewWriteSlot = 0;
    uint64_t previewCmdSeq = 0;

    // Audio-thread-only recording state
    bool audioWasRecording = false;
    uint32_t audioTakeId = 0;
    double audioTakePpq = 0.0;
    double audioLastEmittedPpq = 0.0;
    int64_t audioTakeSamples = 0;
    int audioPrevBlockSamples = 0;
    bool audioHasLastHostPpq = false;
    double audioLastHostPpq = 0.0;
    double audioLastKnownBpm = 120.0;
    double audioLastRecordedBpm = 120.0;

    // Audio-thread-only preview state
    uint64_t audioLastPreviewCmd = 0;
    bool audioPreviewActive = false;
    int audioPreviewSlot = 0;
    size_t audioPreviewIdx = 0;
    double audioPreviewTimeSec = 0.0;
    uint8_t audioPreviewHeldNotes[16][128] {};
    bool audioPreviewSustain[16] {};

    // Message-thread-only take state
    uint32_t currentTakeId = 0;
    uint64_t eventSeqCounter = 0;
    std::vector<StoredEvent> events;
    std::vector<TempoPoint> tempoChanges;
    int openNoteCount[16][128] {};
    double lastNoteOnPpq[16][128] {};
    bool sustainHeld[16] {};
    double lastEventPpq = 0.0;
    double takeDurationPpq = 0.0;
    int noteOnCount = 0;

    bool isRecording() const noexcept { return recording.load(std::memory_order_acquire); }
    bool isPreviewing() const noexcept { return previewPlayingAtomic.load(std::memory_order_acquire); }
    bool hasOverflowed() const noexcept { return overflowed.load(std::memory_order_acquire); }
    bool hadLoopJump() const noexcept { return sawLoopJump.load(std::memory_order_acquire); }
    double getCurrentBpm() const noexcept { return latestBpm.load(std::memory_order_acquire); }
    bool hasTake() const noexcept { return !events.empty(); }
    int getNoteCount() const noexcept { return noteOnCount; }
    int getEventCount() const noexcept { return (int) events.size(); }
    double getTakeDurationBeats() const noexcept {
        if (isRecording())
            return juce::jmax(lastEventPpq, latestTakePpq.load(std::memory_order_acquire));
        return takeDurationPpq;
    }

    // ---- Audio thread methods (strictly allocation-free, lock-free, non-blocking) ----

    static bool isCapturableShortMessage(const juce::MidiMessage& msg) noexcept {
        const int sz = msg.getRawDataSize();
        if (sz < 2 || sz > 3) return false;
        return msg.isNoteOn(false)
            || msg.isNoteOff(true)
            || msg.isController()
            || msg.isPitchWheel()
            || msg.isChannelPressure()
            || msg.isAftertouch();
    }

    void pushRawFromAudioThread(const CapturedRawEvent& ev) noexcept {
        const auto scope = fifo.write(1);
        if (scope.blockSize1 > 0) {
            fifoStorage[(size_t) scope.startIndex1] = ev;
        } else {
            overflowed.store(true, std::memory_order_release);
        }
    }

    void processRecordingAudioBlock(const juce::MidiBuffer& processedMidi,
                                    int numSamples,
                                    double sampleRate,
                                    juce::AudioPlayHead* playHead) noexcept {
        if (numSamples <= 0 || sampleRate <= 0.0) return;

        // Read playhead info even when idle so audioLastKnownBpm stays fresh
        double bpm = audioLastKnownBpm;
        bool hostPlaying = false;
        bool hasHostPpq = false;
        double hostPpq = 0.0;

        if (playHead != nullptr) {
            if (auto pos = playHead->getPosition()) {
                if (auto b = pos->getBpm(); b.hasValue() && *b > 1.0 && *b < 999.0) {
                    bpm = *b;
                    audioLastKnownBpm = bpm;
                }
                hostPlaying = pos->getIsPlaying();
                if (auto p = pos->getPpqPosition(); p.hasValue() && std::isfinite(*p)) {
                    hasHostPpq = true;
                    hostPpq = *p;
                }
            }
        }
        latestBpm.store(bpm, std::memory_order_release);

        if (!recording.load(std::memory_order_acquire)) {
            audioWasRecording = false;
            return;
        }

        const uint32_t tid = activeTakeId.load(std::memory_order_acquire);
        const bool needReset = resetClockOnNextBlock.exchange(false, std::memory_order_acq_rel);

        if (!audioWasRecording || needReset || tid != audioTakeId) {
            audioWasRecording = true;
            audioTakeId = tid;
            audioTakePpq = 0.0;
            audioLastEmittedPpq = 0.0;
            audioTakeSamples = 0;
            audioPrevBlockSamples = 0;
            audioHasLastHostPpq = (hostPlaying && hasHostPpq);
            audioLastHostPpq = hostPpq;
            audioLastRecordedBpm = bpm;

            CapturedRawEvent tempoEv;
            tempoEv.ppq = 0.0;
            tempoEv.bpm = bpm;
            tempoEv.samplePos = 0;
            tempoEv.takeId = tid;
            tempoEv.size = 0;
            tempoEv.kind = KindTempo;
            pushRawFromAudioThread(tempoEv);
        } else {
            const double prevBlockPpq = (double) audioPrevBlockSamples * bpm / (60.0 * sampleRate);
            if (hostPlaying && hasHostPpq) {
                if (audioHasLastHostPpq) {
                    const double delta = hostPpq - audioLastHostPpq;
                    if (delta > 1e-9 && delta <= prevBlockPpq * 4.0 + 1.0) {
                        audioTakePpq += delta;
                    } else {
                        // Loop backward jump, stalled PPQ, or discontinuity -> stay strictly forward-only
                        audioTakePpq += prevBlockPpq;
                        if (delta < -1e-9)
                            sawLoopJump.store(true, std::memory_order_release);
                    }
                } else {
                    audioTakePpq += prevBlockPpq;
                }
                audioLastHostPpq = hostPpq;
                audioHasLastHostPpq = true;
            } else {
                // Stopped transport or no playhead -> monotonic sample clock with last known tempo
                audioTakePpq += prevBlockPpq;
                audioHasLastHostPpq = false;
            }

            if (std::abs(bpm - audioLastRecordedBpm) > 0.01) {
                const double tPpq = (audioTakePpq < audioLastEmittedPpq) ? audioLastEmittedPpq : audioTakePpq;
                audioLastEmittedPpq = tPpq;
                CapturedRawEvent tempoEv;
                tempoEv.ppq = tPpq;
                tempoEv.bpm = bpm;
                tempoEv.samplePos = audioTakeSamples;
                tempoEv.takeId = tid;
                tempoEv.size = 0;
                tempoEv.kind = KindTempo;
                pushRawFromAudioThread(tempoEv);
                audioLastRecordedBpm = bpm;
            }
        }

        for (const auto metadata : processedMidi) {
            const auto msg = metadata.getMessage();
            if (!isCapturableShortMessage(msg)) continue;

            const int clampedOffset = juce::jlimit(0, numSamples - 1, metadata.samplePosition);
            double evPpq = audioTakePpq + (double) clampedOffset * bpm / (60.0 * sampleRate);
            if (evPpq < audioLastEmittedPpq)
                evPpq = audioLastEmittedPpq;
            audioLastEmittedPpq = evPpq;

            CapturedRawEvent ev;
            ev.ppq = evPpq;
            ev.bpm = bpm;
            ev.samplePos = audioTakeSamples + clampedOffset;
            ev.takeId = tid;
            ev.size = (uint8_t) msg.getRawDataSize();
            ev.kind = KindMidi;
            const auto* raw = msg.getRawData();
            for (int k = 0; k < ev.size; ++k) ev.data[k] = raw[k];
            pushRawFromAudioThread(ev);
        }

        audioPrevBlockSamples = numSamples;
        audioTakeSamples += numSamples;
        double blockEndPpq = audioTakePpq + (double) numSamples * bpm / (60.0 * sampleRate);
        if (blockEndPpq < audioLastEmittedPpq)
            blockEndPpq = audioLastEmittedPpq;
        latestTakePpq.store(blockEndPpq, std::memory_order_release);
    }

    void flushPreviewHeldNotes(juce::MidiBuffer& out, int sampleOffset) noexcept {
        for (int ch = 0; ch < 16; ++ch) {
            for (int n = 0; n < 128; ++n) {
                while (audioPreviewHeldNotes[ch][n] > 0) {
                    const uint8_t off[3] = { (uint8_t) (0x80 | ch), (uint8_t) n, 0 };
                    out.addEvent(off, 3, sampleOffset);
                    --audioPreviewHeldNotes[ch][n];
                }
            }
            if (audioPreviewSustain[ch]) {
                const uint8_t susOff[3] = { (uint8_t) (0xB0 | ch), 64, 0 };
                out.addEvent(susOff, 3, sampleOffset);
                audioPreviewSustain[ch] = false;
            }
        }
    }

    void stopPreviewFromAudioThread(juce::MidiBuffer& out) noexcept {
        if (audioPreviewActive) {
            flushPreviewHeldNotes(out, 0);
            audioPreviewActive = false;
            previewPlayingAtomic.store(false, std::memory_order_release);
        }
    }

    void processPreviewAudioBlock(juce::MidiBuffer& out, int numSamples, double sampleRate) noexcept {
        if (numSamples <= 0 || sampleRate <= 0.0) return;

        const uint64_t cmd = previewCmd.load(std::memory_order_acquire);
        if (cmd != audioLastPreviewCmd) {
            audioLastPreviewCmd = cmd;
            const bool isStart = (cmd & 1ULL) != 0;
            const int slot = (int) ((cmd >> 1) & 3ULL);
            if (audioPreviewActive)
                flushPreviewHeldNotes(out, 0);

            if (isStart) {
                audioPreviewSlot = slot;
                audioPreviewIdx = 0;
                audioPreviewTimeSec = 0.0;
                audioPreviewActive = true;
                previewPlayingAtomic.store(true, std::memory_order_release);
            } else {
                audioPreviewActive = false;
                previewPlayingAtomic.store(false, std::memory_order_release);
            }
        }

        if (!audioPreviewActive) return;

        const auto& slot = previewSlots[(size_t) audioPreviewSlot];
        const double blockDur = (double) numSamples / sampleRate;
        const double blockEnd = audioPreviewTimeSec + blockDur;

        while (audioPreviewIdx < slot.events.size() && slot.events[audioPreviewIdx].timeSec < blockEnd) {
            const auto& ev = slot.events[audioPreviewIdx];
            const int offset = juce::jlimit(0, numSamples - 1,
                (int) std::llround((ev.timeSec - audioPreviewTimeSec) * sampleRate));
            out.addEvent(ev.data, ev.size, offset);

            const uint8_t status = ev.data[0] & 0xF0;
            const uint8_t ch = ev.data[0] & 0x0F;
            if (status == 0x90 && ev.size >= 3 && ev.data[2] > 0) {
                if (audioPreviewHeldNotes[ch][ev.data[1]] < 255)
                    ++audioPreviewHeldNotes[ch][ev.data[1]];
            } else if ((status == 0x80 || (status == 0x90 && ev.size >= 3 && ev.data[2] == 0)) && ev.size >= 2) {
                if (audioPreviewHeldNotes[ch][ev.data[1]] > 0)
                    --audioPreviewHeldNotes[ch][ev.data[1]];
            } else if (status == 0xB0 && ev.size >= 3 && ev.data[1] == 64) {
                audioPreviewSustain[ch] = (ev.data[2] >= 64);
            }
            ++audioPreviewIdx;
        }

        audioPreviewTimeSec = blockEnd;

        if (audioPreviewIdx >= slot.events.size()) {
            flushPreviewHeldNotes(out, numSamples - 1);
            audioPreviewActive = false;
            previewPlayingAtomic.store(false, std::memory_order_release);
        }
    }

    // ---- Message thread methods ----

    void resetMessageTakeState() {
        events.clear();
        tempoChanges.clear();
        for (int ch = 0; ch < 16; ++ch) {
            sustainHeld[ch] = false;
            for (int n = 0; n < 128; ++n) {
                openNoteCount[ch][n] = 0;
                lastNoteOnPpq[ch][n] = 0.0;
            }
        }
        lastEventPpq = 0.0;
        takeDurationPpq = 0.0;
        noteOnCount = 0;
        eventSeqCounter = 0;
    }

    void startRecording() {
        stopPreview();
        recording.store(false, std::memory_order_release);
        drainFifo();

        ++currentTakeId;
        resetMessageTakeState();
        overflowed.store(false, std::memory_order_release);
        sawLoopJump.store(false, std::memory_order_release);
        latestTakePpq.store(0.0, std::memory_order_release);
        activeTakeId.store(currentTakeId, std::memory_order_release);
        resetClockOnNextBlock.store(true, std::memory_order_release);
        recording.store(true, std::memory_order_release);
    }

    void stopRecording() {
        if (!recording.exchange(false, std::memory_order_acq_rel))
            return;

        drainFifo();

        const double stopPpq = juce::jmax(lastEventPpq, latestTakePpq.load(std::memory_order_acquire));
        const double minNotePpq = 1.0 / (double) kTicksPerQuarterNote;

        // Close any notes still held at Stop without touching the live hosted synth
        for (int ch = 0; ch < 16; ++ch) {
            for (int n = 0; n < 128; ++n) {
                while (openNoteCount[ch][n] > 0) {
                    const double offPpq = juce::jmax(stopPpq, lastNoteOnPpq[ch][n] + minNotePpq);
                    StoredEvent offEv;
                    offEv.ppq = offPpq;
                    offEv.data[0] = (uint8_t) (0x80 | ch);
                    offEv.data[1] = (uint8_t) n;
                    offEv.data[2] = 0;
                    offEv.size = 3;
                    offEv.seq = ++eventSeqCounter;
                    events.push_back(offEv);
                    lastEventPpq = juce::jmax(lastEventPpq, offPpq);
                    --openNoteCount[ch][n];
                }
            }
            if (sustainHeld[ch]) {
                StoredEvent susOff;
                susOff.ppq = juce::jmax(stopPpq, lastEventPpq);
                susOff.data[0] = (uint8_t) (0xB0 | ch);
                susOff.data[1] = 64;
                susOff.data[2] = 0;
                susOff.size = 3;
                susOff.seq = ++eventSeqCounter;
                events.push_back(susOff);
                lastEventPpq = juce::jmax(lastEventPpq, susOff.ppq);
                sustainHeld[ch] = false;
            }
        }

        if (tempoChanges.empty()) {
            tempoChanges.push_back({ 0.0, latestBpm.load(std::memory_order_acquire) });
        }

        takeDurationPpq = juce::jmax(stopPpq, lastEventPpq);
    }

    void clearTake() {
        stopPreview();
        recording.store(false, std::memory_order_release);
        ++currentTakeId;
        activeTakeId.store(currentTakeId, std::memory_order_release);
        drainFifo();
        resetMessageTakeState();
        overflowed.store(false, std::memory_order_release);
        sawLoopJump.store(false, std::memory_order_release);
        latestTakePpq.store(0.0, std::memory_order_release);
    }

    void drainFifo() {
        const int ready = fifo.getNumReady();
        if (ready <= 0) return;

        const auto scope = fifo.read(ready);
        auto consume = [this](int start, int count) {
            for (int i = 0; i < count; ++i) {
                const auto& raw = fifoStorage[(size_t) (start + i)];
                if (raw.takeId != currentTakeId) continue;

                if (raw.kind == KindTempo) {
                    if (tempoChanges.empty() || std::abs(tempoChanges.back().bpm - raw.bpm) > 0.01) {
                        tempoChanges.push_back({ raw.ppq, raw.bpm });
                    }
                    continue;
                }

                if (raw.size < 2 || raw.size > 3) continue;
                const juce::MidiMessage msg(raw.data, raw.size);

                if (msg.isNoteOn(false)) {
                    const int ch = msg.getChannel() - 1;
                    const int note = msg.getNoteNumber();
                    // Close any already-open note on the same channel/pitch before re-triggering
                    // so SMF export stays strictly paired with no orphan Note-Offs in DAWs/Maschine.
                    while (openNoteCount[ch][note] > 0) {
                        StoredEvent closeEv;
                        closeEv.ppq = raw.ppq;
                        closeEv.data[0] = (uint8_t) (0x80 | ch);
                        closeEv.data[1] = (uint8_t) note;
                        closeEv.data[2] = 0;
                        closeEv.size = 3;
                        closeEv.seq = ++eventSeqCounter;
                        events.push_back(closeEv);
                        --openNoteCount[ch][note];
                    }
                    ++openNoteCount[ch][note];
                    lastNoteOnPpq[ch][note] = raw.ppq;
                    ++noteOnCount;

                    StoredEvent ev;
                    ev.ppq = raw.ppq;
                    ev.size = raw.size;
                    for (int k = 0; k < raw.size; ++k) ev.data[k] = raw.data[k];
                    ev.seq = ++eventSeqCounter;
                    events.push_back(ev);
                    lastEventPpq = juce::jmax(lastEventPpq, raw.ppq);
                } else if (msg.isNoteOff(true)) {
                    const int ch = msg.getChannel() - 1;
                    const int note = msg.getNoteNumber();
                    if (openNoteCount[ch][note] > 0) {
                        --openNoteCount[ch][note];
                        StoredEvent ev;
                        ev.ppq = raw.ppq;
                        // Canonical Note-Off (converts Note-On vel 0 to 0x8n vel 0; preserves 0x8n release velocity)
                        const bool wasVelZeroNoteOn = ((raw.data[0] & 0xF0) == 0x90);
                        ev.data[0] = (uint8_t) (0x80 | ch);
                        ev.data[1] = (uint8_t) note;
                        ev.data[2] = wasVelZeroNoteOn ? 0 : raw.data[2];
                        ev.size = 3;
                        ev.seq = ++eventSeqCounter;
                        events.push_back(ev);
                        lastEventPpq = juce::jmax(lastEventPpq, raw.ppq);
                    }
                } else {
                    if (msg.isController() && msg.getControllerNumber() == 64) {
                        sustainHeld[msg.getChannel() - 1] = (msg.getControllerValue() >= 64);
                    }
                    StoredEvent ev;
                    ev.ppq = raw.ppq;
                    ev.size = raw.size;
                    for (int k = 0; k < raw.size; ++k) ev.data[k] = raw.data[k];
                    ev.seq = ++eventSeqCounter;
                    events.push_back(ev);
                    lastEventPpq = juce::jmax(lastEventPpq, raw.ppq);
                }
            }
        };

        if (scope.blockSize1 > 0) consume(scope.startIndex1, scope.blockSize1);
        if (scope.blockSize2 > 0) consume(scope.startIndex2, scope.blockSize2);
    }

    double ppqToSeconds(double targetPpq) const {
        if (targetPpq <= 0.0) return 0.0;
        if (tempoChanges.empty()) {
            const double bpm = latestBpm.load(std::memory_order_acquire);
            return targetPpq * 60.0 / (bpm > 1.0 ? bpm : 120.0);
        }
        double sec = 0.0;
        double curPpq = 0.0;
        double curBpm = tempoChanges.front().bpm > 1.0 ? tempoChanges.front().bpm : 120.0;

        for (size_t i = 0; i < tempoChanges.size(); ++i) {
            const auto& tp = tempoChanges[i];
            if (tp.ppq <= curPpq) {
                if (tp.bpm > 1.0) curBpm = tp.bpm;
                continue;
            }
            if (tp.ppq >= targetPpq) {
                sec += (targetPpq - curPpq) * 60.0 / curBpm;
                return sec;
            }
            sec += (tp.ppq - curPpq) * 60.0 / curBpm;
            curPpq = tp.ppq;
            if (tp.bpm > 1.0) curBpm = tp.bpm;
        }

        if (targetPpq > curPpq)
            sec += (targetPpq - curPpq) * 60.0 / curBpm;
        return sec;
    }

    static int eventSortPriority(const StoredEvent& ev) noexcept {
        const uint8_t st = ev.data[0] & 0xF0;
        if (st == 0x80) return 0; // Note-Off before Note-On at same timestamp
        if (st == 0xB0 || st == 0xE0 || st == 0xD0 || st == 0xA0) return 1;
        return 2; // Note-On
    }

    bool startPreview() {
        if (isRecording())
            stopRecording();
        else
            drainFifo();

        if (events.empty())
            return false;

        std::vector<StoredEvent> sorted = events;
        std::stable_sort(sorted.begin(), sorted.end(), [](const StoredEvent& a, const StoredEvent& b) {
            const int64_t ta = (int64_t) std::llround(juce::jmax(0.0, a.ppq) * (double) kTicksPerQuarterNote);
            const int64_t tb = (int64_t) std::llround(juce::jmax(0.0, b.ppq) * (double) kTicksPerQuarterNote);
            if (ta != tb) return ta < tb;
            const int pa = eventSortPriority(a);
            const int pb = eventSortPriority(b);
            if (pa != pb) return pa < pb;
            return a.seq < b.seq;
        });

        const int writeIdx = nextPreviewWriteSlot;
        nextPreviewWriteSlot = (nextPreviewWriteSlot + 1) & 3;
        auto& slot = previewSlots[(size_t) writeIdx];
        slot.events.clear();
        slot.events.reserve(sorted.size());

        // Shift so preview starts promptly from the take start (0.0)
        for (const auto& ev : sorted) {
            PreviewEvent pe;
            pe.timeSec = ppqToSeconds(ev.ppq);
            pe.size = ev.size;
            for (int k = 0; k < ev.size; ++k) pe.data[k] = ev.data[k];
            slot.events.push_back(pe);
        }
        slot.durationSec = slot.events.empty() ? 0.0 : slot.events.back().timeSec;

        ++previewCmdSeq;
        const uint64_t packed = (previewCmdSeq << 3) | ((uint64_t) (writeIdx & 3) << 1) | 1ULL;
        previewPlayingAtomic.store(true, std::memory_order_release);
        previewCmd.store(packed, std::memory_order_release);
        return true;
    }

    void stopPreview() {
        ++previewCmdSeq;
        const uint64_t packed = (previewCmdSeq << 3);
        previewPlayingAtomic.store(false, std::memory_order_release);
        previewCmd.store(packed, std::memory_order_release);
    }

    juce::MidiFile buildMidiFile() const {
        juce::MidiFile midiFile;
        midiFile.setTicksPerQuarterNote(kTicksPerQuarterNote);

        juce::MidiMessageSequence seq;

        // Initial tempo event at tick 0 + any captured tempo changes
        if (tempoChanges.empty()) {
            const double bpm = latestBpm.load(std::memory_order_acquire);
            const int mpqn = (int) std::llround(60000000.0 / (bpm > 1.0 ? bpm : 120.0));
            seq.addEvent(juce::MidiMessage::tempoMetaEvent(mpqn), 0.0);
        } else {
            bool hasTickZero = false;
            for (const auto& tp : tempoChanges) {
                const int64_t tick = juce::jmax<int64_t>(0, (int64_t) std::llround(tp.ppq * (double) kTicksPerQuarterNote));
                if (tick == 0) hasTickZero = true;
                const int mpqn = (int) std::llround(60000000.0 / (tp.bpm > 1.0 ? tp.bpm : 120.0));
                seq.addEvent(juce::MidiMessage::tempoMetaEvent(mpqn), (double) tick);
            }
            if (!hasTickZero) {
                const double bpm = tempoChanges.front().bpm > 1.0 ? tempoChanges.front().bpm : 120.0;
                seq.addEvent(juce::MidiMessage::tempoMetaEvent((int) std::llround(60000000.0 / bpm)), 0.0);
            }
        }

        std::vector<StoredEvent> sorted = events;
        std::stable_sort(sorted.begin(), sorted.end(), [](const StoredEvent& a, const StoredEvent& b) {
            const int64_t ta = juce::jmax<int64_t>(0, (int64_t) std::llround(a.ppq * (double) kTicksPerQuarterNote));
            const int64_t tb = juce::jmax<int64_t>(0, (int64_t) std::llround(b.ppq * (double) kTicksPerQuarterNote));
            if (ta != tb) return ta < tb;
            const int pa = eventSortPriority(a);
            const int pb = eventSortPriority(b);
            if (pa != pb) return pa < pb;
            return a.seq < b.seq;
        });

        for (const auto& ev : sorted) {
            const int64_t tick = juce::jmax<int64_t>(0, (int64_t) std::llround(ev.ppq * (double) kTicksPerQuarterNote));
            seq.addEvent(juce::MidiMessage(ev.data, ev.size), (double) tick);
        }

        seq.sort();
        seq.updateMatchedPairs();
        midiFile.addTrack(seq);
        return midiFile;
    }

    bool saveMidiToFile(const juce::File& target, juce::String& errOut) {
        if (isRecording())
            stopRecording();
        else
            drainFifo();

        if (events.empty()) {
            errOut = "Nothing captured to save.";
            return false;
        }

        const auto midiFile = buildMidiFile();
        juce::FileOutputStream out(target);
        if (!out.openedOk()) {
            errOut = "Could not open file for writing: " + target.getFullPathName();
            return false;
        }
        out.setPosition(0);
        out.truncate();
        if (!midiFile.writeTo(out, 1)) {
            errOut = "Failed to write MIDI data.";
            return false;
        }
        out.flush();
        return true;
    }
};
