#define JUCE_GLOBAL_MODULE_SETTINGS_INCLUDED 1
#include "Patch.cpp"
#include <cstdio>
#include <cmath>

struct FakePlayHead : public AudioPlayHead {
    bool playing = true;
    double bpm = 120.0;
    double ppq = 0.0;
    bool providePpq = true;

    Optional<PositionInfo> getPosition() const override {
        PositionInfo info;
        info.setIsPlaying(playing);
        info.setBpm(bpm);
        if (providePpq) info.setPpqPosition(ppq);
        return info;
    }
};

static int gFailures = 0;
#define EXPECT(cond, msg) do { \
    if (!(cond)) { printf("FAIL: %s (line %d)\n", msg, __LINE__); fflush(stdout); ++gFailures; } \
} while (0)

struct ParsedMidStats {
    int tpqn = 0;
    int numTracks = 0;
    int noteOns = 0;
    int noteOffs = 0;
    int ccs = 0;
    int sustainOns = 0;
    int sustainOffs = 0;
    int pitchBends = 0;
    int chanPressures = 0;
    int polyAftertouches = 0;
    int tempoEvents = 0;
    int hangingNotes = 0;
    bool monotonic = true;
    std::vector<int> notePitches;
    std::vector<int> noteVelocities;
};

static ParsedMidStats parseMidiFile(const File& f) {
    ParsedMidStats st;
    FileInputStream in(f);
    if (!in.openedOk()) return st;
    MidiFile mf;
    if (!mf.readFrom(in)) return st;
    st.tpqn = mf.getTimeFormat();
    st.numTracks = mf.getNumTracks();
    if (st.numTracks < 1) return st;

    const auto* tr = mf.getTrack(0);
    double prevTime = -1.0;
    int openCount[16][128] {};

    for (int i = 0; i < tr->getNumEvents(); ++i) {
        const auto* holder = tr->getEventPointer(i);
        const double t = holder->message.getTimeStamp();
        if (t < prevTime - 1e-9) st.monotonic = false;
        prevTime = t;

        const auto& m = holder->message;
        if (m.isTempoMetaEvent()) {
            ++st.tempoEvents;
        } else if (m.isNoteOn(false)) {
            ++st.noteOns;
            ++openCount[m.getChannel() - 1][m.getNoteNumber()];
            st.notePitches.push_back(m.getNoteNumber());
            st.noteVelocities.push_back(m.getVelocity());
        } else if (m.isNoteOff(true)) {
            ++st.noteOffs;
            int& c = openCount[m.getChannel() - 1][m.getNoteNumber()];
            if (c > 0) --c;
        } else if (m.isController()) {
            ++st.ccs;
            if (m.getControllerNumber() == 64) {
                if (m.getControllerValue() >= 64) ++st.sustainOns;
                else ++st.sustainOffs;
            }
        } else if (m.isPitchWheel()) {
            ++st.pitchBends;
        } else if (m.isChannelPressure()) {
            ++st.chanPressures;
        } else if (m.isAftertouch()) {
            ++st.polyAftertouches;
        }
    }
    for (int ch = 0; ch < 16; ++ch)
        for (int n = 0; n < 128; ++n)
            st.hangingNotes += openCount[ch][n];
    return st;
}

static void testSingleChordVelocityControllersAndSave(const File& tmpDir) {
    puts("[Test 1] Chords, varied velocities, vel-0 note-off, overlap, CC64, pitch bend, aftertouch, 960 PPQ export");
    MidiCaptureEngine cap;
    FakePlayHead ph;
    ph.bpm = 128.0;
    ph.ppq = 10.0;
    const double sr = 48000.0;
    const int bs = 480; // 10ms
    const double blockPpq = (double) bs * ph.bpm / (60.0 * sr);

    cap.startRecording();

    // Block 0: stray unmatched Note-Off (should be ignored) + C major chord with distinct velocities + CC64 down + CC1 + PitchBend
    {
        MidiBuffer m;
        m.addEvent(MidiMessage::noteOff(1, 55), 0); // stray leading note-off
        m.addEvent(MidiMessage::controllerEvent(1, 64, 127), 0);
        m.addEvent(MidiMessage::controllerEvent(1, 1, 77), 10);
        m.addEvent(MidiMessage::pitchWheel(1, 10240), 20);
        m.addEvent(MidiMessage::channelPressureChange(1, 64), 30);
        m.addEvent(MidiMessage::aftertouchChange(1, 60, 50), 40);
        m.addEvent(MidiMessage::noteOn(1, 60, (uint8) 64), 50);
        m.addEvent(MidiMessage::noteOn(1, 64, (uint8) 96), 50);
        m.addEvent(MidiMessage::noteOn(1, 67, (uint8) 120), 50);
        cap.processRecordingAudioBlock(m, bs, sr, &ph);
        ph.ppq += blockPpq;
    }

    // Block 1: overlapping second C4 note-on + tempo change to 140 BPM
    ph.bpm = 140.0;
    {
        MidiBuffer m;
        m.addEvent(MidiMessage::noteOn(1, 60, (uint8) 110), 100);
        cap.processRecordingAudioBlock(m, bs, sr, &ph);
        ph.ppq += (double) bs * ph.bpm / (60.0 * sr);
    }

    // Block 2: release E4 via Note-On vel 0, release one C4 via normal Note-Off; leave G4, second C4, and sustain CC64 HELD at Stop
    {
        MidiBuffer m;
        const uint8 velZeroC[3] = { 0x90, 64, 0 };
        m.addEvent(velZeroC, 3, 120);
        m.addEvent(MidiMessage::noteOff(1, 60, (uint8) 0), 200);
        cap.processRecordingAudioBlock(m, bs, sr, &ph);
        ph.ppq += (double) bs * ph.bpm / (60.0 * sr);
    }

    cap.stopRecording();

    EXPECT(cap.getNoteCount() == 4, "Expected 4 Note-Ons (C4, E4, G4, overlapping C4)");
    EXPECT(!cap.hasOverflowed(), "Expected no overflow");

    File midFile = tmpDir.getChildFile("test1_chord_ctrl.mid");
    String err;
    EXPECT(cap.saveMidiToFile(midFile, err), "Save MIDI failed");
    auto st = parseMidiFile(midFile);

    EXPECT(st.tpqn == 960, "Expected 960 PPQ");
    EXPECT(st.numTracks == 1, "Expected 1 track");
    EXPECT(st.monotonic, "Timestamps must be strictly non-decreasing");
    EXPECT(st.noteOns == 4, "Expected 4 Note-Ons in SMF");
    EXPECT(st.noteOffs == 4, "Expected 4 Note-Offs in SMF (including auto-closed held notes)");
    EXPECT(st.hangingNotes == 0, "Expected zero hanging notes");
    EXPECT(st.sustainOns == 1 && st.sustainOffs == 1, "Expected sustain CC64 on + auto-closed off at Stop");
    EXPECT(st.ccs >= 3, "Expected CC64 on/off + CC1");
    EXPECT(st.pitchBends == 1, "Expected 1 pitch bend");
    EXPECT(st.chanPressures == 1, "Expected 1 channel pressure");
    EXPECT(st.polyAftertouches == 1, "Expected 1 poly aftertouch");
    EXPECT(st.tempoEvents == 2, "Expected 2 tempo events (128 -> 140 BPM)");
    EXPECT(st.noteVelocities.size() == 4 && st.noteVelocities[0] == 64 && st.noteVelocities[1] == 96 && st.noteVelocities[2] == 120 && st.noteVelocities[3] == 110,
           "Velocities must be preserved");
}

static void testLoopBackwardJumpAndStoppedTransport(const File& tmpDir) {
    puts("[Test 2] Loop backward PPQ jump + stopped host transport (monotonic clock, no discard)");
    MidiCaptureEngine cap;
    FakePlayHead ph;
    ph.bpm = 120.0;
    ph.ppq = 7.98;
    const double sr = 48000.0;
    const int bs = 512;
    const double blockPpq = (double) bs * ph.bpm / (60.0 * sr);

    cap.startRecording();

    // Block 0: playing near loop end (ppq = 7.98)
    {
        MidiBuffer m;
        m.addEvent(MidiMessage::noteOn(2, 62, (uint8) 90), 0);
        cap.processRecordingAudioBlock(m, bs, sr, &ph);
    }

    // Block 1: host loops backward to ppq = 0.0!
    ph.ppq = 0.0;
    {
        MidiBuffer m;
        m.addEvent(MidiMessage::noteOff(2, 62), 100);
        m.addEvent(MidiMessage::noteOn(2, 65, (uint8) 100), 200);
        cap.processRecordingAudioBlock(m, bs, sr, &ph);
    }

    // Block 2: normal forward after loop
    ph.ppq += blockPpq;
    {
        MidiBuffer m;
        m.addEvent(MidiMessage::noteOff(2, 65), 100);
        cap.processRecordingAudioBlock(m, bs, sr, &ph);
    }

    // Block 3 & 4: host transport STOPS (must NOT discard take; advances via sample time)
    ph.playing = false;
    {
        MidiBuffer m;
        m.addEvent(MidiMessage::noteOn(2, 69, (uint8) 88), 50);
        cap.processRecordingAudioBlock(m, bs, sr, &ph);
    }
    {
        MidiBuffer m;
        m.addEvent(MidiMessage::noteOff(2, 69), 250);
        cap.processRecordingAudioBlock(m, bs, sr, &ph);
    }

    cap.stopRecording();

    EXPECT(cap.hadLoopJump(), "Expected loop jump flag set");
    EXPECT(cap.getNoteCount() == 3, "Expected all 3 notes across loop + stopped transport");

    File midFile = tmpDir.getChildFile("test2_loop_stopped.mid");
    String err;
    EXPECT(cap.saveMidiToFile(midFile, err), "Save MIDI failed for loop/stopped test");
    auto st = parseMidiFile(midFile);
    EXPECT(st.monotonic, "Exported MIDI timestamps must never move backward across loops/stops");
    EXPECT(st.noteOns == 3 && st.noteOffs == 3 && st.hangingNotes == 0, "Expected 3 matched notes, 0 hanging");
}

static void testPreviewNonFeedbackStopFlushAndClear() {
    puts("[Test 3] Preview playback, non-feedback, mid-note Stop flush, and Clear");
    MidiCaptureEngine cap;
    const double sr = 48000.0;
    const int bs = 512;

    cap.startRecording();
    {
        MidiBuffer m;
        m.addEvent(MidiMessage::noteOn(1, 72, (uint8) 100), 0);
        cap.processRecordingAudioBlock(m, bs, sr, nullptr);
    }
    for (int i = 0; i < 10; ++i) {
        MidiBuffer empty;
        cap.processRecordingAudioBlock(empty, bs, sr, nullptr);
    }
    {
        MidiBuffer m;
        m.addEvent(MidiMessage::noteOff(1, 72), 0);
        cap.processRecordingAudioBlock(m, bs, sr, nullptr);
    }
    cap.stopRecording();
    EXPECT(cap.getNoteCount() == 1, "Expected 1 captured note");

    // Start preview and run 2 blocks (note is sounding), then stop mid-note
    EXPECT(cap.startPreview(), "startPreview should succeed");
    int previewNoteOns = 0, previewNoteOffs = 0;
    for (int i = 0; i < 3; ++i) {
        MidiBuffer out;
        cap.processPreviewAudioBlock(out, bs, sr);
        for (const auto meta : out) {
            if (meta.getMessage().isNoteOn(false)) ++previewNoteOns;
            if (meta.getMessage().isNoteOff(true)) ++previewNoteOffs;
        }
    }
    EXPECT(previewNoteOns == 1, "Preview should have emitted Note-On");
    EXPECT(previewNoteOffs == 0, "Note should still be sounding before Stop");

    cap.stopPreview();
    {
        MidiBuffer out;
        cap.processPreviewAudioBlock(out, bs, sr);
        for (const auto meta : out) {
            if (meta.getMessage().isNoteOff(true)) ++previewNoteOffs;
        }
    }
    EXPECT(previewNoteOffs == 1, "Stopping preview mid-note must flush Note-Off cleanly");
    EXPECT(!cap.isPreviewing(), "Preview should be stopped");
    EXPECT(cap.getNoteCount() == 1, "Preview must not feed back into recorded take");

    // Clear take
    cap.clearTake();
    EXPECT(!cap.hasTake() && cap.getNoteCount() == 0, "Clear must reset take");
    EXPECT(!cap.startPreview(), "Preview on empty take must return false");
}

static void testFifoOverflowFlag() {
    puts("[Test 4] Lock-free FIFO overflow detection (non-blocking)");
    MidiCaptureEngine cap;
    cap.startRecording();
    MidiCaptureEngine::CapturedRawEvent ev;
    ev.takeId = cap.activeTakeId.load();
    ev.kind = MidiCaptureEngine::KindMidi;
    ev.size = 3;
    ev.data[0] = 0x90; ev.data[1] = 60; ev.data[2] = 80;
    for (int i = 0; i < MidiCaptureEngine::kFifoCapacity + 16; ++i) {
        cap.pushRawFromAudioThread(ev);
    }
    EXPECT(cap.hasOverflowed(), "Expected overflow flag when pushing beyond FIFO capacity");
    cap.clearTake();
    EXPECT(!cap.hasOverflowed(), "Clear must reset overflow flag");
}

static void testChordjamIntoSurgeCaptureAndPreview(const File& tmpDir) {
    puts("[Test 5] Live Patch integration: Chordjam -> Capture -> Surge XT + Preview audio + Save MIDI");
    String root = "C:\\Program Files\\Common Files\\VST3\\";
    Patch p;
    p.prepareToPlay(48000, 512);
    if (!p.load(1, root + "Surge Synth Team\\Surge XT.vst3")) {
        printf("FAIL: Could not load Surge XT: %s\n", p.message.toRawUTF8());
        ++gFailures;
        return;
    }
    if (!p.load(0, root + "Chordjam_64.vst3")) {
        printf("FAIL: Could not load Chordjam: %s\n", p.message.toRawUTF8());
        ++gFailures;
        return;
    }

    FakePlayHead ph;
    ph.bpm = 120.0;
    ph.ppq = 0.0;
    p.setPlayHead(&ph);

    AudioBuffer<float> audio(2, 512);
    MidiBuffer midi;
    p.processBlock(audio, midi); // warm-up

    p.capture.startRecording();
    float livePeak = 0.0f;
    for (int i = 0; i < 40; ++i) {
        midi.clear();
        if (i == 2) midi.addEvent(MidiMessage::noteOn(1, 60, (uint8) 95), 0);
        if (i == 20) midi.addEvent(MidiMessage::noteOff(1, 60), 0);
        p.processBlock(audio, midi);
        livePeak = jmax(livePeak, audio.getMagnitude(0, 512));
        ph.ppq += 512.0 * ph.bpm / (60.0 * 48000.0);
        if (i % 5 == 0) p.capture.drainFifo();
    }
    p.capture.stopRecording();

    printf("  Live Chordjam->Surge peak: %.4f, captured notes: %d, events: %d\n",
           livePeak, p.capture.getNoteCount(), p.capture.getEventCount());
    EXPECT(livePeak > 0.001f, "Live Chordjam->Surge should produce audio");
    EXPECT(p.capture.getNoteCount() >= 1, "Should capture at least 1 processed note from Chordjam");

    File midFile = tmpDir.getChildFile("test5_chordjam_capture.mid");
    String err;
    EXPECT(p.capture.saveMidiToFile(midFile, err), "Saving Chordjam capture to .mid failed");
    auto dragDir=midFile.getParentDirectory().getChildFile("drag-test");
    auto first=makeDragFile(p.capture,dragDir,err);
    auto second=makeDragFile(p.capture,dragDir,err);
    EXPECT(first.existsAsFile() && second.existsAsFile() && first!=second,"Unique drag files");
    EXPECT(first.hasIdenticalContentTo(midFile) && second.hasIdenticalContentTo(midFile),"Drag matches Save MIDI");
    EXPECT(parseMidiFile(first).tpqn==960,"Drag MIDI resolution");
    MidiCaptureEngine empty;
    EXPECT(makeDragFile(empty,dragDir,err)==File(),"Reject empty drag");
    first.deleteFile(); second.deleteFile();
    auto st = parseMidiFile(midFile);
    printf("  Saved .mid: tpqn=%d, noteOns=%d, noteOffs=%d, hanging=%d, monotonic=%d\n",
           st.tpqn, st.noteOns, st.noteOffs, st.hangingNotes, st.monotonic ? 1 : 0);
    EXPECT(st.tpqn == 960 && st.noteOns >= 1 && st.noteOns == st.noteOffs && st.hangingNotes == 0 && st.monotonic,
           "Chordjam exported .mid must be valid 960 PPQ with zero hanging notes");

    // Verify Preview plays into Surge XT with NO live MIDI input and produces audio
    p.panic = true;
    for (int i = 0; i < 20; ++i) { midi.clear(); p.processBlock(audio, midi); } // let tail settle
    const int notesBeforePreview = p.capture.getNoteCount();
    EXPECT(p.capture.startPreview(), "Preview of Chordjam take should start");
    float previewPeak = 0.0f;
    for (int i = 0; i < 50; ++i) {
        midi.clear();
        p.processBlock(audio, midi);
        previewPeak = jmax(previewPeak, audio.getMagnitude(0, 512));
    }
    p.capture.drainFifo();
    printf("  Preview into Surge XT peak: %.4f\n", previewPeak);
    EXPECT(previewPeak > 0.001f, "Preview playback into Surge XT should produce audio");
    EXPECT(p.capture.getNoteCount() == notesBeforePreview, "Preview must not alter captured take");

    p.setPlayHead(nullptr);
    p.releaseResources();
}

int main() {
    ScopedJuceInitialiser_GUI init;
    File tmpDir = File::getCurrentWorkingDirectory().getChildFile("build-030/test-midi-out");
    tmpDir.createDirectory();

    {
        MidiDragButton btn;
        int starts=0;
        btn.beginDrag=[&]{ ++starts; };
        auto event=[&](float distance){
            return MouseEvent(Desktop::getInstance().getMainMouseSource(),Point<float>(distance,0),
                ModifierKeys(ModifierKeys::leftButtonModifier),1,0,0,0,0,&btn,&btn,
                Time::getCurrentTime(),Point<float>(),Time::getCurrentTime(),1,distance>0);
        };
        btn.mouseDown(event(0)); btn.mouseDrag(event(2)); btn.mouseUp(event(2));
        EXPECT(starts==0,"Click and jitter should not drag");
        btn.mouseDown(event(0)); btn.mouseDrag(event(6)); btn.mouseDrag(event(18)); btn.mouseUp(event(18));
        EXPECT(starts==1,"One drag per gesture");
        btn.setEnabled(false); btn.mouseDown(event(0)); btn.mouseDrag(event(10));
        EXPECT(starts==1,"Disabled button cannot drag");
    }
    testSingleChordVelocityControllersAndSave(tmpDir);
    testLoopBackwardJumpAndStoppedTransport(tmpDir);
    testPreviewNonFeedbackStopFlushAndClear();
    testFifoOverflowFlag();
    testChordjamIntoSurgeCaptureAndPreview(tmpDir);

    if (gFailures == 0) {
        puts("ALL v0.3.0 CAPTURE AND DRAG TESTS PASSED");
        return 0;
    } else {
        printf("FAILED: %d assertion(s)\n", gFailures);
        return 1;
    }
}
