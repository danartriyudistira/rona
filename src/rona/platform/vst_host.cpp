#include "rona/platform/vst_host.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <unordered_map>

#include <QByteArray>
#include <QCloseEvent>
#include <QDialog>
#include <QMetaObject>
#include <QPointer>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#include <dlfcn.h>
#endif

namespace rona {
namespace {

namespace fs = std::filesystem;

#if defined(_WIN32) || defined(__APPLE__)

#if defined(_WIN32)
#define RONA_VST2_CALLBACK __cdecl
#define RONA_VST3_CALL __stdcall
#else
#define RONA_VST2_CALLBACK
#define RONA_VST3_CALL
#endif

// ============================================================================
// 1. Minimal Self-Contained VST 2.4 C ABI (Windows x64 / macOS x64+arm64)
// ============================================================================

struct Vst2AEffect;
using Vst2HostCallback = intptr_t(RONA_VST2_CALLBACK*)(Vst2AEffect* effect, int32_t opcode,
                                                       int32_t index, intptr_t value, void* ptr,
                                                       float opt);
using Vst2DispatcherProc = intptr_t(RONA_VST2_CALLBACK*)(Vst2AEffect* effect, int32_t opcode,
                                                         int32_t index, intptr_t value, void* ptr,
                                                         float opt);
using Vst2ProcessProc = void(RONA_VST2_CALLBACK*)(Vst2AEffect* effect, float** inputs,
                                                  float** outputs, int32_t sampleFrames);
using Vst2SetParamProc = void(RONA_VST2_CALLBACK*)(Vst2AEffect* effect, int32_t index,
                                                   float parameter);
using Vst2GetParamProc = float(RONA_VST2_CALLBACK*)(Vst2AEffect* effect, int32_t index);

struct Vst2AEffect {
    int32_t magic; // 'VstP' = 0x56737450
    Vst2DispatcherProc dispatcher;
    Vst2ProcessProc deprecatedProcess;
    Vst2SetParamProc setParameter;
    Vst2GetParamProc getParameter;
    int32_t numPrograms;
    int32_t numParams;
    int32_t numInputs;
    int32_t numOutputs;
    int32_t flags;
    intptr_t resvd1;
    intptr_t resvd2;
    int32_t initialDelay;
    int32_t realQualities;
    int32_t offQualities;
    float ioRatio;
    void* object;
    void* user;
    int32_t uniqueID;
    int32_t version;
    Vst2ProcessProc processReplacing;
    void* processDoubleReplacing;
    char future[56];
};

struct Vst2ERect {
    int16_t top;
    int16_t left;
    int16_t bottom;
    int16_t right;
};

struct Vst2Event {
    int32_t type; // 1 = kVstMidiType
    int32_t byteSize;
    int32_t deltaFrames;
    int32_t flags;
    char data[16];
};

struct Vst2MidiEvent {
    int32_t type;        // 1
    int32_t byteSize;    // sizeof(Vst2MidiEvent)
    int32_t deltaFrames;
    int32_t flags;
    int32_t noteLength;
    int32_t noteOffset;
    char midiData[4];
    char detune;
    char noteOffVelocity;
    char reserved1;
    char reserved2;
};

struct Vst2EventsBlock {
    int32_t numEvents = 0;
    intptr_t reserved = 0;
    Vst2Event* events[256]{};
};

struct Vst2TimeInfo {
    double samplePos = 0.0;
    double sampleRate = 48000.0;
    double nanoSeconds = 0.0;
    double ppqPos = 0.0;
    double tempo = 120.0;
    double barStartPos = 0.0;
    double cycleStartPos = 0.0;
    double cycleEndPos = 4.0;
    int32_t timeSigNumerator = 4;
    int32_t timeSigDenominator = 4;
    int32_t smpteOffset = 0;
    int32_t smpteFrameRate = 1;
    int32_t samplesToNextClock = 0;
    int32_t flags = 0;
};

constexpr int32_t kVst2Magic = 0x56737450;
constexpr int32_t kEffOpen = 0;
constexpr int32_t kEffClose = 1;
constexpr int32_t kEffGetParamName = 8;
constexpr int32_t kEffSetSampleRate = 10;
constexpr int32_t kEffSetBlockSize = 11;
constexpr int32_t kEffMainsChanged = 12;
constexpr int32_t kEffEditGetRect = 13;
constexpr int32_t kEffEditOpen = 14;
constexpr int32_t kEffEditClose = 15;
constexpr int32_t kEffEditIdle = 19;
constexpr int32_t kEffGetChunk = 23;
constexpr int32_t kEffSetChunk = 24;
constexpr int32_t kEffProcessEvents = 25;
constexpr int32_t kEffGetEffectName = 45;
constexpr int32_t kEffStartProcess = 71;
constexpr int32_t kEffStopProcess = 72;

constexpr int32_t kEffFlagsHasEditor = 1 << 0;
constexpr int32_t kEffFlagsProgramChunks = 1 << 5;
constexpr int32_t kEffFlagsIsSynth = 1 << 8;

// ============================================================================
// 2. Minimal Self-Contained Steinberg VST 3 ABI (Windows x64 / macOS)
// ============================================================================

using Vst3Tuid = uint8_t[16];
using Vst3Result = int32_t;
constexpr Vst3Result kVst3ResultOk = 0;
constexpr Vst3Result kVst3ResultFalse = 1;
constexpr Vst3Result kVst3NoInterface = static_cast<int32_t>(0x80004002L);
constexpr Vst3Result kVst3InvalidArg = static_cast<int32_t>(0x80070057L);

struct Vst3UidVal {
    uint8_t b[16];
};

// Steinberg INLINE_UID layout. Windows uses COM GUID byte order (Data1/2/3
// little-endian); macOS uses the plain big-endian TUID layout.
constexpr Vst3UidVal makeVst3Uid(uint32_t l1, uint32_t l2, uint32_t l3, uint32_t l4) {
#if defined(_WIN32)
    return Vst3UidVal{{
        static_cast<uint8_t>(l1 & 0xFFu),
        static_cast<uint8_t>((l1 >> 8) & 0xFFu),
        static_cast<uint8_t>((l1 >> 16) & 0xFFu),
        static_cast<uint8_t>((l1 >> 24) & 0xFFu),
        static_cast<uint8_t>((l2 >> 16) & 0xFFu),
        static_cast<uint8_t>((l2 >> 24) & 0xFFu),
        static_cast<uint8_t>(l2 & 0xFFu),
        static_cast<uint8_t>((l2 >> 8) & 0xFFu),
        static_cast<uint8_t>((l3 >> 24) & 0xFFu),
        static_cast<uint8_t>((l3 >> 16) & 0xFFu),
        static_cast<uint8_t>((l3 >> 8) & 0xFFu),
        static_cast<uint8_t>(l3 & 0xFFu),
        static_cast<uint8_t>((l4 >> 24) & 0xFFu),
        static_cast<uint8_t>((l4 >> 16) & 0xFFu),
        static_cast<uint8_t>((l4 >> 8) & 0xFFu),
        static_cast<uint8_t>(l4 & 0xFFu),
    }};
#else
    return Vst3UidVal{{
        static_cast<uint8_t>((l1 >> 24) & 0xFFu),
        static_cast<uint8_t>((l1 >> 16) & 0xFFu),
        static_cast<uint8_t>((l1 >> 8) & 0xFFu),
        static_cast<uint8_t>(l1 & 0xFFu),
        static_cast<uint8_t>((l2 >> 24) & 0xFFu),
        static_cast<uint8_t>((l2 >> 16) & 0xFFu),
        static_cast<uint8_t>((l2 >> 8) & 0xFFu),
        static_cast<uint8_t>(l2 & 0xFFu),
        static_cast<uint8_t>((l3 >> 24) & 0xFFu),
        static_cast<uint8_t>((l3 >> 16) & 0xFFu),
        static_cast<uint8_t>((l3 >> 8) & 0xFFu),
        static_cast<uint8_t>(l3 & 0xFFu),
        static_cast<uint8_t>((l4 >> 24) & 0xFFu),
        static_cast<uint8_t>((l4 >> 16) & 0xFFu),
        static_cast<uint8_t>((l4 >> 8) & 0xFFu),
        static_cast<uint8_t>(l4 & 0xFFu),
    }};
#endif
}

bool uidEqual(const uint8_t* a, const Vst3UidVal& b) {
    return std::memcmp(a, b.b, 16) == 0;
}

constexpr Vst3UidVal kIidFUnknown = makeVst3Uid(0x00000000, 0x00000000, 0xC0000000, 0x00000046);
constexpr Vst3UidVal kIidIComponent = makeVst3Uid(0xE831FF31, 0xF2D54301, 0x928EBBEE, 0x25697802);
constexpr Vst3UidVal kIidIAudioProcessor = makeVst3Uid(0x42043F99, 0xB7DA453C, 0xA569E79D, 0x9AAEC33D);
constexpr Vst3UidVal kIidIEditController = makeVst3Uid(0xDCD7BBE3, 0x7742448D, 0xA874AACC, 0x979C759E);
constexpr Vst3UidVal kIidIConnectionPoint = makeVst3Uid(0x70A4156F, 0x6E6E4026, 0x989148BF, 0xAA60D8D1);
constexpr Vst3UidVal kIidIComponentHandler = makeVst3Uid(0x93A0BEA3, 0x0BD045DB, 0x8E890B0C, 0xC1E46AC6);
constexpr Vst3UidVal kIidIHostApplication = makeVst3Uid(0x58E595CC, 0xDB2D4969, 0x8B6AAF8C, 0x36A664E5);
constexpr Vst3UidVal kIidIBStream = makeVst3Uid(0xC3BF6EA2, 0x30994752, 0x9B6BF990, 0x1EE33E9B);
constexpr Vst3UidVal kIidIEventList = makeVst3Uid(0x3A2C4214, 0x346349FE, 0xB2C4F397, 0xB9695A44);
constexpr Vst3UidVal kIidIParameterChanges = makeVst3Uid(0xA4779663, 0x0BB64A56, 0xB44384A8, 0x466FEB9D);
constexpr Vst3UidVal kIidIPlugFrame = makeVst3Uid(0x367FAF01, 0xAFA94693, 0x8D4DA2A0, 0xED0882A3);

#if defined(__APPLE__)
constexpr const char* kEditorPlatformType = "NSView";
#else
constexpr const char* kEditorPlatformType = "HWND";
#endif

#pragma pack(push, 8)

class Vst3FUnknown {
public:
    virtual Vst3Result RONA_VST3_CALL queryInterface(const Vst3Tuid iid, void** obj) = 0;
    virtual uint32_t RONA_VST3_CALL addRef() = 0;
    virtual uint32_t RONA_VST3_CALL release() = 0;
};

struct Vst3FactoryInfo {
    char vendor[64];
    char url[256];
    char email[128];
    int32_t flags;
};

struct Vst3PClassInfo {
    Vst3Tuid cid;
    int32_t cardinality;
    char category[32];
    char name[64];
};

class Vst3IPluginFactory : public Vst3FUnknown {
public:
    virtual Vst3Result RONA_VST3_CALL getFactoryInfo(Vst3FactoryInfo* info) = 0;
    virtual int32_t RONA_VST3_CALL countClasses() = 0;
    virtual Vst3Result RONA_VST3_CALL getClassInfo(int32_t index, Vst3PClassInfo* info) = 0;
    virtual Vst3Result RONA_VST3_CALL createInstance(const char* cid, const char* iid, void** obj) = 0;
};

class Vst3IPluginBase : public Vst3FUnknown {
public:
    virtual Vst3Result RONA_VST3_CALL initialize(Vst3FUnknown* context) = 0;
    virtual Vst3Result RONA_VST3_CALL terminate() = 0;
};

class Vst3IBStream : public Vst3FUnknown {
public:
    virtual Vst3Result RONA_VST3_CALL read(void* buffer, int32_t numBytes, int32_t* numBytesRead) = 0;
    virtual Vst3Result RONA_VST3_CALL write(void* buffer, int32_t numBytes, int32_t* numBytesWritten) = 0;
    virtual Vst3Result RONA_VST3_CALL seek(int64_t pos, int32_t mode, int64_t* result) = 0;
    virtual Vst3Result RONA_VST3_CALL tell(int64_t* pos) = 0;
};

struct Vst3BusInfo {
    int32_t mediaType; // 0 = kAudio, 1 = kEvent
    int32_t direction; // 0 = kInput, 1 = kOutput
    int32_t channelCount;
    char16_t name[128];
    int32_t busType;
    uint32_t flags;
};

struct Vst3RoutingInfo {
    int32_t mediaType;
    int32_t busIndex;
    int32_t channel;
};

class Vst3IComponent : public Vst3IPluginBase {
public:
    virtual Vst3Result RONA_VST3_CALL getControllerClassId(Vst3Tuid classId) = 0;
    virtual Vst3Result RONA_VST3_CALL setIoMode(int32_t mode) = 0;
    virtual int32_t RONA_VST3_CALL getBusCount(int32_t type, int32_t dir) = 0;
    virtual Vst3Result RONA_VST3_CALL getBusInfo(int32_t type, int32_t dir, int32_t index,
                                            Vst3BusInfo& bus) = 0;
    virtual Vst3Result RONA_VST3_CALL getRoutingInfo(Vst3RoutingInfo& inInfo,
                                                Vst3RoutingInfo& outInfo) = 0;
    virtual Vst3Result RONA_VST3_CALL activateBus(int32_t type, int32_t dir, int32_t index,
                                             uint8_t state) = 0;
    virtual Vst3Result RONA_VST3_CALL setActive(uint8_t state) = 0;
    virtual Vst3Result RONA_VST3_CALL setState(Vst3IBStream* state) = 0;
    virtual Vst3Result RONA_VST3_CALL getState(Vst3IBStream* state) = 0;
};

struct Vst3ProcessSetup {
    int32_t processMode;        // 0 = kRealtime
    int32_t symbolicSampleSize; // 0 = kSample32
    int32_t maxSamplesPerBlock;
    double sampleRate;
};

struct Vst3AudioBusBuffers {
    int32_t numChannels = 0;
    uint64_t silenceFlags = 0;
    union {
        float** channelBuffers32 = nullptr;
        double** channelBuffers64;
    };
};

struct Vst3NoteOnEvent {
    int16_t channel;
    int16_t pitch;
    float tuning;
    float velocity;
    int32_t length;
    int32_t noteId;
};

struct Vst3NoteOffEvent {
    int16_t channel;
    int16_t pitch;
    float velocity;
    int32_t noteId;
    float tuning;
};

struct Vst3Event {
    int32_t busIndex;
    int32_t sampleOffset;
    double ppqPosition;
    uint16_t flags;
    uint16_t type; // 0 = kNoteOnEvent, 1 = kNoteOffEvent
    // The real VST3 Event union has 8-byte alignment (pointer payloads such as DataEvent /
    // ChordEvent) and is therefore placed at offset 24, size 24. Matching it exactly is
    // required or plug-ins read garbage note data from our input event list.
    union alignas(8) {
        Vst3NoteOnEvent noteOn;
        Vst3NoteOffEvent noteOff;
        uint8_t rawPad[24];
        void* alignPtr;
    };
};
static_assert(sizeof(Vst3Event) == 48, "Vst3Event must match the VST3 SDK Event layout");

class Vst3IEventList : public Vst3FUnknown {
public:
    virtual int32_t RONA_VST3_CALL getEventCount() = 0;
    virtual Vst3Result RONA_VST3_CALL getEvent(int32_t index, Vst3Event& e) = 0;
    virtual Vst3Result RONA_VST3_CALL addEvent(Vst3Event& e) = 0;
};

class Vst3IParamValueQueue : public Vst3FUnknown {
public:
    virtual uint32_t RONA_VST3_CALL getParameterId() = 0;
    virtual int32_t RONA_VST3_CALL getPointCount() = 0;
    virtual Vst3Result RONA_VST3_CALL getPoint(int32_t index, int32_t& sampleOffset, double& value) = 0;
    virtual Vst3Result RONA_VST3_CALL addPoint(int32_t sampleOffset, double value, int32_t& index) = 0;
};

class Vst3IParameterChanges : public Vst3FUnknown {
public:
    virtual int32_t RONA_VST3_CALL getParameterCount() = 0;
    virtual Vst3IParamValueQueue* RONA_VST3_CALL getParameterData(int32_t index) = 0;
    virtual Vst3IParamValueQueue* RONA_VST3_CALL addParameterData(const uint32_t& id, int32_t& index) = 0;
};

struct Vst3FrameRate {
    uint32_t framesPerSecond = 30;
    uint32_t flags = 0;
};

struct Vst3Chord {
    uint8_t keyNote = 0;
    uint8_t rootNote = 0;
    int16_t chordMask = 0;
};

struct Vst3ProcessContext {
    uint32_t state = 0;
    double sampleRate = 48000.0;
    int64_t projectTimeSamples = 0;
    int64_t systemTime = 0;
    int64_t continousTimeSamples = 0;
    double projectTimeMusic = 0.0;
    double barPositionMusic = 0.0;
    double cycleStartMusic = 0.0;
    double cycleEndMusic = 4.0;
    double tempo = 120.0;
    int32_t timeSigNumerator = 4;
    int32_t timeSigDenominator = 4;
    Vst3Chord chord{};
    int32_t smpteOffsetSubframes = 0;
    Vst3FrameRate frameRate{};
    int32_t samplesToNextClock = 0;
};

struct Vst3ProcessData {
    int32_t processMode = 0;
    int32_t symbolicSampleSize = 0;
    int32_t numSamples = 0;
    int32_t numInputs = 0;
    int32_t numOutputs = 0;
    Vst3AudioBusBuffers* inputs = nullptr;
    Vst3AudioBusBuffers* outputs = nullptr;
    Vst3IParameterChanges* inputParameterChanges = nullptr;
    Vst3IParameterChanges* outputParameterChanges = nullptr;
    Vst3IEventList* inputEvents = nullptr;
    Vst3IEventList* outputEvents = nullptr;
    Vst3ProcessContext* processContext = nullptr;
};

class Vst3IAudioProcessor : public Vst3FUnknown {
public:
    virtual Vst3Result RONA_VST3_CALL setBusArrangements(uint64_t* inputs, int32_t numIns,
                                                    uint64_t* outputs, int32_t numOuts) = 0;
    virtual Vst3Result RONA_VST3_CALL getBusArrangement(int32_t dir, int32_t index, uint64_t& arr) = 0;
    virtual Vst3Result RONA_VST3_CALL canProcessSampleSize(int32_t symbolicSampleSize) = 0;
    virtual uint32_t RONA_VST3_CALL getLatencySamples() = 0;
    virtual Vst3Result RONA_VST3_CALL setupProcessing(Vst3ProcessSetup& setup) = 0;
    virtual Vst3Result RONA_VST3_CALL setProcessing(uint8_t state) = 0;
    virtual Vst3Result RONA_VST3_CALL process(Vst3ProcessData& data) = 0;
    virtual uint32_t RONA_VST3_CALL getTailSamples() = 0;
};

struct Vst3ParameterInfo {
    uint32_t id;
    char16_t title[128];
    char16_t shortTitle[128];
    char16_t units[128];
    int32_t stepCount;
    double defaultNormalizedValue;
    int32_t unitId;
    int32_t flags;
};

struct Vst3ViewRect {
    int32_t left = 0;
    int32_t top = 0;
    int32_t right = 800;
    int32_t bottom = 520;
};

class Vst3IPlugView;

class Vst3IPlugFrame : public Vst3FUnknown {
public:
    virtual Vst3Result RONA_VST3_CALL resizeView(Vst3IPlugView* view, Vst3ViewRect* newSize) = 0;
};

class Vst3IPlugView : public Vst3FUnknown {
public:
    virtual Vst3Result RONA_VST3_CALL isPlatformTypeSupported(const char* type) = 0;
    virtual Vst3Result RONA_VST3_CALL attached(void* parent, const char* type) = 0;
    virtual Vst3Result RONA_VST3_CALL removed() = 0;
    virtual Vst3Result RONA_VST3_CALL onWheel(float distance) = 0;
    virtual Vst3Result RONA_VST3_CALL onKeyDown(char16_t key, int16_t keyCode, int16_t modifiers) = 0;
    virtual Vst3Result RONA_VST3_CALL onKeyUp(char16_t key, int16_t keyCode, int16_t modifiers) = 0;
    virtual Vst3Result RONA_VST3_CALL getSize(Vst3ViewRect* size) = 0;
    virtual Vst3Result RONA_VST3_CALL onSize(Vst3ViewRect* newSize) = 0;
    virtual Vst3Result RONA_VST3_CALL onFocus(uint8_t state) = 0;
    virtual Vst3Result RONA_VST3_CALL setFrame(Vst3IPlugFrame* frame) = 0;
    virtual Vst3Result RONA_VST3_CALL canResize() = 0;
    virtual Vst3Result RONA_VST3_CALL checkSizeConstraint(Vst3ViewRect* rect) = 0;
};

class Vst3IComponentHandler : public Vst3FUnknown {
public:
    virtual Vst3Result RONA_VST3_CALL beginEdit(uint32_t id) = 0;
    virtual Vst3Result RONA_VST3_CALL performEdit(uint32_t id, double valueNormalized) = 0;
    virtual Vst3Result RONA_VST3_CALL endEdit(uint32_t id) = 0;
    virtual Vst3Result RONA_VST3_CALL restartComponent(int32_t flags) = 0;
};

class Vst3IEditController : public Vst3IPluginBase {
public:
    virtual Vst3Result RONA_VST3_CALL setComponentState(Vst3IBStream* state) = 0;
    virtual Vst3Result RONA_VST3_CALL setState(Vst3IBStream* state) = 0;
    virtual Vst3Result RONA_VST3_CALL getState(Vst3IBStream* state) = 0;
    virtual int32_t RONA_VST3_CALL getParameterCount() = 0;
    virtual Vst3Result RONA_VST3_CALL getParameterInfo(int32_t paramIndex, Vst3ParameterInfo& info) = 0;
    virtual Vst3Result RONA_VST3_CALL getParamStringByValue(uint32_t id, double valueNormalized,
                                                       char16_t string[128]) = 0;
    virtual Vst3Result RONA_VST3_CALL getParamValueByString(uint32_t id, char16_t* string,
                                                       double& valueNormalized) = 0;
    virtual double RONA_VST3_CALL normalizedParamToPlain(uint32_t id, double valueNormalized) = 0;
    virtual double RONA_VST3_CALL plainParamToNormalized(uint32_t id, double plainValue) = 0;
    virtual double RONA_VST3_CALL getParamNormalized(uint32_t id) = 0;
    virtual Vst3Result RONA_VST3_CALL setParamNormalized(uint32_t id, double value) = 0;
    virtual Vst3Result RONA_VST3_CALL setComponentHandler(Vst3IComponentHandler* handler) = 0;
    virtual Vst3IPlugView* RONA_VST3_CALL createView(const char* name) = 0;
};

class Vst3IConnectionPoint : public Vst3FUnknown {
public:
    virtual Vst3Result RONA_VST3_CALL connect(Vst3IConnectionPoint* other) = 0;
    virtual Vst3Result RONA_VST3_CALL disconnect(Vst3IConnectionPoint* other) = 0;
    virtual Vst3Result RONA_VST3_CALL notify(Vst3FUnknown* message) = 0;
};

class Vst3IHostApplication : public Vst3FUnknown {
public:
    virtual Vst3Result RONA_VST3_CALL getName(char16_t name[128]) = 0;
    virtual Vst3Result RONA_VST3_CALL createInstance(Vst3Tuid cid, Vst3Tuid iid, void** obj) = 0;
};

#pragma pack(pop)

// --- Host helper COM implementations ----------------------------------------

class Vst3HostAppImpl final : public Vst3IHostApplication {
public:
    Vst3Result RONA_VST3_CALL queryInterface(const Vst3Tuid iid, void** obj) override {
        if (uidEqual(iid, kIidFUnknown) || uidEqual(iid, kIidIHostApplication)) {
            *obj = static_cast<Vst3IHostApplication*>(this);
            return kVst3ResultOk;
        }
        *obj = nullptr;
        return kVst3NoInterface;
    }
    uint32_t RONA_VST3_CALL addRef() override { return 100; }
    uint32_t RONA_VST3_CALL release() override { return 100; }

    Vst3Result RONA_VST3_CALL getName(char16_t name[128]) override {
        static constexpr char16_t kHost[] = u"RONA Audiovisual Workstation";
        std::memset(name, 0, sizeof(char16_t) * 128);
        std::memcpy(name, kHost, sizeof(kHost));
        return kVst3ResultOk;
    }
    Vst3Result RONA_VST3_CALL createInstance(Vst3Tuid, Vst3Tuid, void** obj) override {
        if (obj) *obj = nullptr;
        return kVst3NoInterface;
    }
};

class Vst3MemStream final : public Vst3IBStream {
public:
    std::vector<uint8_t> data;
    size_t pos = 0;

    Vst3Result RONA_VST3_CALL queryInterface(const Vst3Tuid iid, void** obj) override {
        if (uidEqual(iid, kIidFUnknown) || uidEqual(iid, kIidIBStream)) {
            *obj = static_cast<Vst3IBStream*>(this);
            return kVst3ResultOk;
        }
        *obj = nullptr;
        return kVst3NoInterface;
    }
    uint32_t RONA_VST3_CALL addRef() override { return 1; }
    uint32_t RONA_VST3_CALL release() override { return 1; }

    Vst3Result RONA_VST3_CALL read(void* buffer, int32_t numBytes, int32_t* numBytesRead) override {
        if (!buffer || numBytes < 0) return kVst3InvalidArg;
        const size_t avail = pos < data.size() ? (data.size() - pos) : 0;
        const size_t n = std::min(avail, static_cast<size_t>(numBytes));
        if (n > 0) std::memcpy(buffer, data.data() + pos, n);
        pos += n;
        if (numBytesRead) *numBytesRead = static_cast<int32_t>(n);
        return kVst3ResultOk;
    }
    Vst3Result RONA_VST3_CALL write(void* buffer, int32_t numBytes, int32_t* numBytesWritten) override {
        if (!buffer || numBytes < 0) return kVst3InvalidArg;
        const size_t endPos = pos + static_cast<size_t>(numBytes);
        if (endPos > data.size()) data.resize(endPos);
        if (numBytes > 0) std::memcpy(data.data() + pos, buffer, static_cast<size_t>(numBytes));
        pos = endPos;
        if (numBytesWritten) *numBytesWritten = numBytes;
        return kVst3ResultOk;
    }
    Vst3Result RONA_VST3_CALL seek(int64_t offset, int32_t mode, int64_t* result) override {
        int64_t target = 0;
        if (mode == 0) target = offset;
        else if (mode == 1) target = static_cast<int64_t>(pos) + offset;
        else if (mode == 2) target = static_cast<int64_t>(data.size()) + offset;
        if (target < 0) return kVst3InvalidArg;
        pos = static_cast<size_t>(target);
        if (result) *result = target;
        return kVst3ResultOk;
    }
    Vst3Result RONA_VST3_CALL tell(int64_t* outPos) override {
        if (outPos) *outPos = static_cast<int64_t>(pos);
        return kVst3ResultOk;
    }
};

class Vst3StaticEventList final : public Vst3IEventList {
public:
    std::array<Vst3Event, 256> events{};
    int32_t count = 0;

    void clear() { count = 0; }

    Vst3Result RONA_VST3_CALL queryInterface(const Vst3Tuid iid, void** obj) override {
        if (uidEqual(iid, kIidFUnknown) || uidEqual(iid, kIidIEventList)) {
            *obj = static_cast<Vst3IEventList*>(this);
            return kVst3ResultOk;
        }
        *obj = nullptr;
        return kVst3NoInterface;
    }
    uint32_t RONA_VST3_CALL addRef() override { return 1; }
    uint32_t RONA_VST3_CALL release() override { return 1; }

    int32_t RONA_VST3_CALL getEventCount() override { return count; }
    Vst3Result RONA_VST3_CALL getEvent(int32_t index, Vst3Event& e) override {
        if (index < 0 || index >= count) return kVst3InvalidArg;
        e = events[static_cast<size_t>(index)];
        return kVst3ResultOk;
    }
    Vst3Result RONA_VST3_CALL addEvent(Vst3Event& e) override {
        if (count >= static_cast<int32_t>(events.size())) return kVst3ResultFalse;
        events[static_cast<size_t>(count++)] = e;
        return kVst3ResultOk;
    }
};

class Vst3EmptyParamChanges final : public Vst3IParameterChanges {
public:
    struct SingleQueue final : public Vst3IParamValueQueue {
        uint32_t id = 0;
        double value = 0.0;
        Vst3Result RONA_VST3_CALL queryInterface(const Vst3Tuid, void** obj) override {
            if (obj) *obj = nullptr;
            return kVst3NoInterface;
        }
        uint32_t RONA_VST3_CALL addRef() override { return 1; }
        uint32_t RONA_VST3_CALL release() override { return 1; }
        uint32_t RONA_VST3_CALL getParameterId() override { return id; }
        int32_t RONA_VST3_CALL getPointCount() override { return 1; }
        Vst3Result RONA_VST3_CALL getPoint(int32_t index, int32_t& sampleOffset, double& outVal) override {
            if (index != 0) return kVst3InvalidArg;
            sampleOffset = 0;
            outVal = value;
            return kVst3ResultOk;
        }
        Vst3Result RONA_VST3_CALL addPoint(int32_t, double v, int32_t& index) override {
            value = v;
            index = 0;
            return kVst3ResultOk;
        }
    };

    std::array<SingleQueue, 32> queues{};
    int32_t count = 0;
    void clear() { count = 0; }

    Vst3Result RONA_VST3_CALL queryInterface(const Vst3Tuid iid, void** obj) override {
        if (uidEqual(iid, kIidFUnknown) || uidEqual(iid, kIidIParameterChanges)) {
            *obj = static_cast<Vst3IParameterChanges*>(this);
            return kVst3ResultOk;
        }
        *obj = nullptr;
        return kVst3NoInterface;
    }
    uint32_t RONA_VST3_CALL addRef() override { return 1; }
    uint32_t RONA_VST3_CALL release() override { return 1; }
    int32_t RONA_VST3_CALL getParameterCount() override { return count; }
    Vst3IParamValueQueue* RONA_VST3_CALL getParameterData(int32_t index) override {
        if (index < 0 || index >= count) return nullptr;
        return &queues[static_cast<size_t>(index)];
    }
    Vst3IParamValueQueue* RONA_VST3_CALL addParameterData(const uint32_t& id, int32_t& index) override {
        if (count >= static_cast<int32_t>(queues.size())) return nullptr;
        index = count++;
        queues[static_cast<size_t>(index)].id = id;
        return &queues[static_cast<size_t>(index)];
    }
};

std::string utf16ToUtf8(const char16_t* s, size_t maxChars = 128) {
    if (!s || !*s) return {};
    size_t len = 0;
    while (len < maxChars && s[len] != 0) ++len;
    if (len == 0) return {};
    return QString::fromUtf16(reinterpret_cast<const char16_t*>(s),
                              static_cast<qsizetype>(len))
        .toStdString();
}

std::string pathToUtf8(const fs::path& p) {
#if defined(_WIN32)
    return QString::fromStdWString(p.wstring()).toStdString();
#else
    return p.string();
#endif
}

fs::path utf8ToPath(const std::string& s) {
#if defined(_WIN32)
    return fs::path(QString::fromStdString(s).toStdWString());
#else
    return fs::path(s);
#endif
}

bool hasPluginBinaryExtension(const fs::path& p) {
    std::string ext = pathToUtf8(p.extension());
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
#if defined(_WIN32)
    return ext == ".vst3" || ext == ".dll";
#else
    return ext == ".vst3" || ext == ".vst" || ext == ".dylib";
#endif
}

std::string readBundleExecutableName(const fs::path& bundle) {
    std::ifstream in((bundle / "Contents" / "Info.plist").string());
    if (!in) return {};
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const std::string key = "CFBundleExecutable";
    const size_t k = text.find(key);
    if (k == std::string::npos) return {};
    const size_t s = text.find("<string>", k);
    if (s == std::string::npos) return {};
    const size_t e = text.find("</string>", s + 8);
    if (e == std::string::npos) return {};
    return text.substr(s + 8, e - (s + 8));
}

fs::path findMacBundleBinary(const fs::path& bundle) {
    std::error_code ec;
    const fs::path macos = bundle / "Contents" / "MacOS";
    if (!fs::is_directory(macos, ec)) return {};
    if (const std::string exe = readBundleExecutableName(bundle); !exe.empty()) {
        const fs::path candidate = macos / exe;
        if (fs::is_regular_file(candidate, ec)) return candidate;
    }
    const std::string stem = pathToUtf8(bundle.stem());
    fs::path fallback;
    for (const auto& entry : fs::directory_iterator(macos, ec)) {
        if (ec) break;
        if (!entry.is_regular_file(ec)) continue;
        const fs::path& candidate = entry.path();
        if (pathToUtf8(candidate.filename()) == stem ||
            pathToUtf8(candidate.stem()) == stem)
            return candidate;
        if (fallback.empty()) {
            const fs::perms perms = fs::status(candidate, ec).permissions();
            if (ec) continue;
            if ((perms & (fs::perms::owner_exec | fs::perms::group_exec |
                          fs::perms::others_exec)) != fs::perms::none)
                fallback = candidate;
        }
    }
    return fallback;
}

fs::path findPluginBinaryInDir(const fs::path& dir) {
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return {};
    fs::path vst3;
    fs::path dll;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (ec) break;
        if (!entry.is_regular_file(ec)) continue;
        const fs::path& candidate = entry.path();
        std::string ext = pathToUtf8(candidate.extension());
        std::transform(ext.begin(), ext.end(), ext.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
#if defined(_WIN32)
        if (ext == ".vst3" && vst3.empty()) vst3 = candidate;
        else if (ext == ".dll" && dll.empty()) dll = candidate;
#else
        (void)ext;
        (void)vst3;
        (void)dll;
        return candidate;
#endif
    }
#if defined(_WIN32)
    if (!vst3.empty()) return vst3;
    if (!dll.empty()) return dll;
#endif
    return {};
}

fs::path resolveVstBinaryPath(const fs::path& input) {
    std::error_code ec;
    if (!fs::is_directory(input, ec)) return input;
#if defined(_WIN32)
    // Standard Windows VST3 bundle: Foo.vst3/Contents/x86_64-win/Foo.vst3 (or .dll).
    const fs::path win64 = input / "Contents" / "x86_64-win";
    if (fs::path found = findPluginBinaryInDir(win64); !found.empty()) return found;
    // Some bundles put the binary directly in the selected folder.
    if (fs::path found = findPluginBinaryInDir(input); !found.empty()) return found;
    // Fallback: shallow recursive search for non-standard bundle layouts.
    for (auto it = fs::recursive_directory_iterator(
             input, fs::directory_options::skip_permission_denied, ec);
         it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (ec) break;
        if (it->is_regular_file(ec) && hasPluginBinaryExtension(it->path())) return it->path();
        if (it.depth() >= 4) it.disable_recursion_pending();
    }
    return input;
#else
    // macOS VST3/VST2 bundle: Foo.vst3/Contents/MacOS/Foo or Foo.vst/Contents/MacOS/Foo.
    if (fs::path found = findMacBundleBinary(input); !found.empty()) return found;
    if (fs::path found = findPluginBinaryInDir(input / "Contents" / "MacOS");
        !found.empty())
        return found;
    if (fs::path found = findPluginBinaryInDir(input); !found.empty()) return found;
    return input;
#endif
}

#if defined(_WIN32)
using VstModule = HMODULE;

VstModule loadVstModule(const fs::path& path, std::string* outDetail) {
    VstModule mod = LoadLibraryExW(path.wstring().c_str(), nullptr,
                                   LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!mod && outDetail) {
        const unsigned long err = GetLastError();
        char* buffer = nullptr;
        const unsigned long flags = FORMAT_MESSAGE_ALLOCATE_BUFFER |
                                    FORMAT_MESSAGE_FROM_SYSTEM |
                                    FORMAT_MESSAGE_IGNORE_INSERTS;
        const unsigned long len = FormatMessageA(
            flags, nullptr, err, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
            reinterpret_cast<char*>(&buffer), 0, nullptr);
        std::string msg;
        if (len && buffer) {
            msg.assign(buffer, len);
            while (!msg.empty() && (msg.back() == '\r' || msg.back() == '\n' || msg.back() == ' '))
                msg.pop_back();
        }
        if (buffer) LocalFree(buffer);
        *outDetail = "error " + std::to_string(err) + (msg.empty() ? "" : ": " + msg);
    }
    return mod;
}

void* vstSymbol(VstModule mod, const char* name) {
    return mod ? reinterpret_cast<void*>(GetProcAddress(mod, name)) : nullptr;
}

void freeVstModule(VstModule mod) {
    if (mod) FreeLibrary(mod);
}
#else
using VstModule = void*;

VstModule loadVstModule(const fs::path& path, std::string* outDetail) {
    dlerror();
    void* mod = dlopen(path.string().c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!mod && outDetail) {
        const char* err = dlerror();
        *outDetail = err ? err : "dlopen failed";
    }
    return mod;
}

void* vstSymbol(VstModule mod, const char* name) {
    return mod ? dlsym(mod, name) : nullptr;
}

void freeVstModule(VstModule mod) {
    if (mod) dlclose(mod);
}
#endif

#endif // _WIN32

} // namespace

// ============================================================================
// VstPluginInstance::Impl
// ============================================================================

struct VstPluginInstance::Impl
#if defined(_WIN32) || defined(__APPLE__)
    : public Vst3IComponentHandler,
      public Vst3IPlugFrame
#endif
{
    std::string displayName;
    std::string originalPath;
    bool isVst3Plugin = false;
    bool isSynth = false;
    bool editorSupported = false;
    double sr = 48000.0;
    int maxBlock = 2048;

    // Pre-allocated audio buffers (zero heap allocation in processAudio)
    std::vector<float> inBuf;
    std::vector<float> outBuf;
    std::array<float*, 16> inPtrs{};
    std::array<float*, 16> outPtrs{};
    int numInChannels = 2;
    int numOutChannels = 2;
    bool hasAudioInput = true;

    // Lock-free UI -> Audio parameter edit ring
    struct PendingParamEdit {
        std::atomic<uint32_t> id{0};
        std::atomic<float> value{0.0f};
        std::atomic<bool> ready{false};
    };
    std::array<PendingParamEdit, 32> pendingParamEdits{};
    std::atomic<uint32_t> paramWriteIdx{0};

    std::atomic<bool> pendingAllNotesOff{false};
    QPointer<QWidget> hostDialogWidget;
    QPointer<QDialog> activeEditorDialog;

#if defined(_WIN32) || defined(__APPLE__)
    VstModule module = nullptr;
#if defined(__APPLE__)
    CFBundleRef macBundle = nullptr;
#endif

    // VST2 fields
    Vst2AEffect* vst2 = nullptr;
    Vst2TimeInfo vst2Time{};
    Vst2EventsBlock vst2Events{};
    std::array<Vst2MidiEvent, 256> vst2MidiPool{};

    // VST3 fields
    using ExitDllProc = bool (*)();
    ExitDllProc vst3ExitDll = nullptr;
    Vst3HostAppImpl vst3HostApp;
    Vst3IPluginFactory* vst3Factory = nullptr;
    Vst3IComponent* vst3Component = nullptr;
    Vst3IAudioProcessor* vst3Processor = nullptr;
    Vst3IEditController* vst3Controller = nullptr;
    bool vst3SingleComponent = false;
    bool vst3ComponentInitialized = false;
    bool vst3ControllerInitialized = false;
    bool vst3ComponentActive = false;
    bool vst3Processing = false;
    Vst3IPlugView* vst3View = nullptr;
    Vst3StaticEventList vst3InEvents;
    Vst3StaticEventList vst3OutEvents;
    Vst3EmptyParamChanges vst3InParams;
    Vst3EmptyParamChanges vst3OutParams;
    Vst3ProcessContext vst3Context{};
    int64_t totalSamplesProcessed = 0;

    // Vst3IComponentHandler & Vst3IPlugFrame
    Vst3Result RONA_VST3_CALL queryInterface(const Vst3Tuid iid, void** obj) override {
        if (uidEqual(iid, kIidFUnknown) || uidEqual(iid, kIidIComponentHandler)) {
            *obj = static_cast<Vst3IComponentHandler*>(this);
            return kVst3ResultOk;
        }
        if (uidEqual(iid, kIidIPlugFrame)) {
            *obj = static_cast<Vst3IPlugFrame*>(this);
            return kVst3ResultOk;
        }
        *obj = nullptr;
        return kVst3NoInterface;
    }
    uint32_t RONA_VST3_CALL addRef() override { return 100; }
    uint32_t RONA_VST3_CALL release() override { return 100; }

    Vst3Result RONA_VST3_CALL beginEdit(uint32_t) override { return kVst3ResultOk; }
    Vst3Result RONA_VST3_CALL performEdit(uint32_t id, double valueNormalized) override {
        queueParamEdit(id, static_cast<float>(valueNormalized));
        return kVst3ResultOk;
    }
    Vst3Result RONA_VST3_CALL endEdit(uint32_t) override { return kVst3ResultOk; }
    Vst3Result RONA_VST3_CALL restartComponent(int32_t) override { return kVst3ResultOk; }

    Vst3Result RONA_VST3_CALL resizeView(Vst3IPlugView* view, Vst3ViewRect* newSize) override {
        if (!view || !newSize) return kVst3InvalidArg;
        view->onSize(newSize);
        if (hostDialogWidget) {
            const int w = std::max(160, static_cast<int>(newSize->right - newSize->left));
            const int h = std::max(100, static_cast<int>(newSize->bottom - newSize->top));
            hostDialogWidget->setFixedSize(w, h);
            if (QWidget* tl = hostDialogWidget->window()) tl->adjustSize();
        }
        return kVst3ResultOk;
    }

    static intptr_t RONA_VST2_CALLBACK vst2HostCallback(Vst2AEffect* effect, int32_t opcode,
                                                        int32_t index, intptr_t value, void* ptr,
                                                        float) {
        Impl* self = (effect && effect->user) ? static_cast<Impl*>(effect->user) : nullptr;
        switch (opcode) {
        case 1: return 2400; // audioMasterVersion (VST 2.4)
        case 7:              // audioMasterGetTime
            return self ? reinterpret_cast<intptr_t>(&self->vst2Time) : 0;
        case 15: { // audioMasterSizeWindow (index = width, value = height)
            if (self && self->hostDialogWidget) {
                const int w = std::clamp(static_cast<int>(index), 160, 2560);
                const int h = std::clamp(static_cast<int>(value), 100, 1600);
                QPointer<QWidget> target = self->hostDialogWidget;
                QMetaObject::invokeMethod(
                    target,
                    [target, w, h] {
                        if (!target) return;
                        target->setFixedSize(w, h);
                        if (QWidget* tl = target->window()) tl->adjustSize();
                    },
                    Qt::QueuedConnection);
            }
            return 1;
        }
        case 16: return self ? static_cast<intptr_t>(self->sr) : 48000; // GetSampleRate
        case 17: return self ? self->maxBlock : 1024;                   // GetBlockSize
        case 32: // audioMasterGetVendorString
        case 33: // audioMasterGetProductString
            if (ptr) std::strcpy(static_cast<char*>(ptr), "RONA");
            return 1;
        case 34: return 1000; // audioMasterGetVendorVersion
        case 37: return 1;    // audioMasterCanDo
        case 42: return 0;    // audioMasterGetCurrentProcessLevel
        default: (void)value; return 0;
        }
    }
#endif

    void queueParamEdit(uint32_t id, float val) {
        const uint32_t slot = paramWriteIdx.fetch_add(1, std::memory_order_relaxed) %
                              static_cast<uint32_t>(pendingParamEdits.size());
        pendingParamEdits[slot].id.store(id, std::memory_order_relaxed);
        pendingParamEdits[slot].value.store(std::clamp(val, 0.0f, 1.0f), std::memory_order_relaxed);
        pendingParamEdits[slot].ready.store(true, std::memory_order_release);
    }

    void allocateBuffers() {
        // Always keep two host buffers available for the stereo wiring even when the
        // plug-in bus is mono; the VST3 bus numChannels field still carries the real count.
        const int chIn = std::max(2, std::clamp(numInChannels, 1, 16));
        const int chOut = std::max(2, std::clamp(numOutChannels, 1, 16));
        inBuf.assign(static_cast<size_t>(chIn * maxBlock), 0.0f);
        outBuf.assign(static_cast<size_t>(chOut * maxBlock), 0.0f);
        inPtrs.fill(nullptr);
        outPtrs.fill(nullptr);
        for (int c = 0; c < chIn; ++c) inPtrs[static_cast<size_t>(c)] = inBuf.data() + c * maxBlock;
        for (int c = 0; c < chOut; ++c) outPtrs[static_cast<size_t>(c)] = outBuf.data() + c * maxBlock;
    }

    ~Impl() {
#if defined(_WIN32) || defined(__APPLE__)
        if (vst3View) {
            vst3View->setFrame(nullptr);
            vst3View->removed();
            vst3View->release();
            vst3View = nullptr;
        }
        if (vst2) {
            vst2->dispatcher(vst2, kEffStopProcess, 0, 0, nullptr, 0.0f);
            vst2->dispatcher(vst2, kEffMainsChanged, 0, 0, nullptr, 0.0f);
            vst2->dispatcher(vst2, kEffClose, 0, 0, nullptr, 0.0f);
            vst2 = nullptr;
        }
        if (vst3Processor) {
            if (vst3Processing) {
                vst3Processor->setProcessing(0);
                vst3Processing = false;
            }
            vst3Processor->release();
            vst3Processor = nullptr;
        }
        if (vst3Controller) {
            vst3Controller->setComponentHandler(nullptr);
            if (vst3ControllerInitialized && !vst3SingleComponent)
                vst3Controller->terminate();
            vst3ControllerInitialized = false;
            vst3Controller->release();
            vst3Controller = nullptr;
        }
        if (vst3Component) {
            if (vst3ComponentActive) {
                vst3Component->setActive(0);
                vst3ComponentActive = false;
            }
            if (vst3ComponentInitialized) {
                vst3Component->terminate();
                vst3ComponentInitialized = false;
            }
            vst3Component->release();
            vst3Component = nullptr;
        }
        if (vst3Factory) {
            vst3Factory->release();
            vst3Factory = nullptr;
        }
        if (vst3ExitDll) {
            vst3ExitDll();
            vst3ExitDll = nullptr;
        }
#if defined(__APPLE__)
        if (macBundle) {
            CFRelease(macBundle);
            macBundle = nullptr;
        }
#endif
        if (module) {
            freeVstModule(module);
            module = nullptr;
        }
#endif
    }
};

VstPluginInstance::VstPluginInstance() : impl_(std::make_unique<Impl>()) {}
VstPluginInstance::~VstPluginInstance() = default;

bool VstPluginInstance::valid() const {
#if defined(_WIN32) || defined(__APPLE__)
    return impl_ && (impl_->vst2 != nullptr || impl_->vst3Processor != nullptr);
#else
    return false;
#endif
}

const std::string& VstPluginInstance::name() const { return impl_->displayName; }
const std::string& VstPluginInstance::path() const { return impl_->originalPath; }
bool VstPluginInstance::isInstrument() const { return impl_->isSynth; }
bool VstPluginInstance::hasEditor() const { return impl_->editorSupported; }

std::shared_ptr<VstPluginInstance> VstPluginInstance::load(const std::string& rawPath,
                                                           double sampleRate, int maxBlockSize,
                                                           std::string* outError,
                                                           const std::string* initialStateBase64) {
#if defined(_WIN32) || defined(__APPLE__)
    if (rawPath.empty()) {
        if (outError) *outError = "Empty plugin path";
        return nullptr;
    }
    const fs::path inputPath = utf8ToPath(rawPath);
    const fs::path binPath = resolveVstBinaryPath(inputPath);
    std::error_code ec;
    if (!fs::exists(binPath, ec)) {
        if (outError) *outError = "Plugin binary not found: " + pathToUtf8(binPath);
        return nullptr;
    }

    std::string loadDetail;
    VstModule mod = loadVstModule(binPath, &loadDetail);
    if (!mod) {
        if (outError)
            *outError = "Could not load plugin (" + loadDetail + "): " + pathToUtf8(binPath);
        return nullptr;
    }

    auto inst = std::make_shared<VstPluginInstance>();
    Impl& d = *inst->impl_;
    d.module = mod;
    d.originalPath = rawPath;
    d.displayName = pathToUtf8(inputPath.stem());
    d.sr = sampleRate > 8000.0 ? sampleRate : 48000.0;
    d.maxBlock = std::clamp(maxBlockSize, 64, 4096);

    // 1. Check for VST 3 GetPluginFactory first
    using GetFactoryProc = Vst3IPluginFactory* (*)();
    using InitDllProc = bool (*)();
#if defined(__APPLE__)
    // On macOS VST3 bundles export bundleEntry(CFBundleRef), GetPluginFactory and
    // bundleExit. Create the CFBundle for the selected .vst3 bundle so plug-ins that use
    // the bundle API can locate their resources.
    std::error_code bundleEc;
    if (fs::is_directory(inputPath, bundleEc)) {
        const std::string bundlePath = pathToUtf8(inputPath);
        CFURLRef url = CFURLCreateFromFileSystemRepresentation(
            kCFAllocatorDefault, reinterpret_cast<const UInt8*>(bundlePath.c_str()),
            static_cast<CFIndex>(bundlePath.size()), true);
        if (url) {
            d.macBundle = CFBundleCreate(kCFAllocatorDefault, url);
            CFRelease(url);
        }
    }
    using BundleEntryProc = bool (*)(CFBundleRef);
    if (auto bundleEntry = reinterpret_cast<BundleEntryProc>(vstSymbol(mod, "bundleEntry"))) {
        bundleEntry(d.macBundle);
    }
    d.vst3ExitDll = reinterpret_cast<Impl::ExitDllProc>(vstSymbol(mod, "bundleExit"));
    if (!d.vst3ExitDll)
        d.vst3ExitDll = reinterpret_cast<Impl::ExitDllProc>(vstSymbol(mod, "ExitDll"));
#else
    if (auto initDll = reinterpret_cast<InitDllProc>(vstSymbol(mod, "InitDll"))) {
        initDll();
    }
    d.vst3ExitDll = reinterpret_cast<Impl::ExitDllProc>(vstSymbol(mod, "ExitDll"));
#endif
    if (auto getFactory = reinterpret_cast<GetFactoryProc>(vstSymbol(mod, "GetPluginFactory"))) {
        d.vst3Factory = getFactory();
        if (!d.vst3Factory) {
            if (outError) *outError = "VST3 GetPluginFactory returned null";
            return nullptr;
        }

        const int32_t numClasses = d.vst3Factory->countClasses();
        // Prefer classes that instantiate successfully; some shells export several Audio
        // Module Classes and only one is the real component.
        int32_t chosenIdx = -1;
        Vst3PClassInfo chosenInfo{};
        void* compObj = nullptr;
        for (int32_t i = 0; i < numClasses; ++i) {
            Vst3PClassInfo info{};
            if (d.vst3Factory->getClassInfo(i, &info) != kVst3ResultOk) continue;
            if (std::strcmp(info.category, "Audio Module Class") != 0) continue;
            void* candidate = nullptr;
            if (d.vst3Factory->createInstance(reinterpret_cast<const char*>(info.cid),
                                              reinterpret_cast<const char*>(kIidIComponent.b),
                                              &candidate) == kVst3ResultOk &&
                candidate) {
                chosenIdx = i;
                chosenInfo = info;
                compObj = candidate;
                break;
            }
        }
        if (chosenIdx < 0 || !compObj) {
            if (outError) *outError = "No instantiable Audio Module Class found in VST3";
            return nullptr;
        }
        if (chosenInfo.name[0] != '\0') d.displayName = chosenInfo.name;
        d.vst3Component = static_cast<Vst3IComponent*>(compObj);

        // getControllerClassId is specified for the Created (pre-initialize) state; create
        // the separate controller here when available and fall back to querying after
        // initialize for single-component plug-ins.
        Vst3Tuid ctrlCid{};
        bool haveControllerCid = false;
        if (d.vst3Component->getControllerClassId(ctrlCid) == kVst3ResultOk) {
            haveControllerCid = true;
            void* ctrlObj = nullptr;
            if (d.vst3Factory->createInstance(reinterpret_cast<const char*>(ctrlCid),
                                              reinterpret_cast<const char*>(kIidIEditController.b),
                                              &ctrlObj) == kVst3ResultOk &&
                ctrlObj) {
                d.vst3Controller = static_cast<Vst3IEditController*>(ctrlObj);
            }
        }

        if (d.vst3Component->initialize(&d.vst3HostApp) != kVst3ResultOk) {
            if (outError) *outError = "VST3 IComponent::initialize failed";
            return nullptr;
        }
        d.vst3ComponentInitialized = true;

        void* procObj = nullptr;
        if (d.vst3Component->queryInterface(kIidIAudioProcessor.b, &procObj) != kVst3ResultOk ||
            !procObj) {
            if (outError) *outError = "VST3 missing IAudioProcessor";
            return nullptr;
        }
        d.vst3Processor = static_cast<Vst3IAudioProcessor*>(procObj);

        if (!d.vst3Controller) {
            void* ctrlObj = nullptr;
            if (d.vst3Component->queryInterface(kIidIEditController.b, &ctrlObj) ==
                    kVst3ResultOk &&
                ctrlObj) {
                d.vst3Controller = static_cast<Vst3IEditController*>(ctrlObj);
                d.vst3SingleComponent = true;
            } else if (!haveControllerCid &&
                       d.vst3Component->getControllerClassId(ctrlCid) == kVst3ResultOk) {
                if (d.vst3Factory->createInstance(
                        reinterpret_cast<const char*>(ctrlCid),
                        reinterpret_cast<const char*>(kIidIEditController.b), &ctrlObj) ==
                        kVst3ResultOk &&
                    ctrlObj) {
                    d.vst3Controller = static_cast<Vst3IEditController*>(ctrlObj);
                }
            }
        }
        if (d.vst3Controller && !d.vst3SingleComponent) {
            if (d.vst3Controller->initialize(&d.vst3HostApp) == kVst3ResultOk) {
                d.vst3ControllerInitialized = true;
            } else {
                std::fprintf(stderr, "rona-vst: VST3 controller initialize failed: %s\n",
                             pathToUtf8(binPath).c_str());
                d.vst3Controller->release();
                d.vst3Controller = nullptr;
            }
        }

        // Connect split component <-> controller via IConnectionPoint if supported
        if (d.vst3Controller && !d.vst3SingleComponent) {
            void* cpA = nullptr;
            void* cpB = nullptr;
            if (d.vst3Component->queryInterface(kIidIConnectionPoint.b, &cpA) == kVst3ResultOk &&
                d.vst3Controller->queryInterface(kIidIConnectionPoint.b, &cpB) == kVst3ResultOk &&
                cpA && cpB) {
                static_cast<Vst3IConnectionPoint*>(cpA)->connect(static_cast<Vst3IConnectionPoint*>(cpB));
                static_cast<Vst3IConnectionPoint*>(cpB)->connect(static_cast<Vst3IConnectionPoint*>(cpA));
                static_cast<Vst3IConnectionPoint*>(cpA)->release();
                static_cast<Vst3IConnectionPoint*>(cpB)->release();
            }
            Vst3MemStream syncStream;
            if (d.vst3Component->getState(&syncStream) == kVst3ResultOk && !syncStream.data.empty()) {
                syncStream.pos = 0;
                d.vst3Controller->setComponentState(&syncStream);
            }
        }
        if (d.vst3Controller) {
            d.vst3Controller->setComponentHandler(&d);
            if (Vst3IPlugView* testView = d.vst3Controller->createView("editor")) {
                d.editorSupported =
                    (testView->isPlatformTypeSupported(kEditorPlatformType) == kVst3ResultOk);
                testView->release();
            }
        }

        // Restore saved state BEFORE activation/processing (some VST3 plug-ins reject or
        // ignore setState once active).
        if (initialStateBase64 && !initialStateBase64->empty()) {
            const QByteArray decoded = QByteArray::fromBase64(
                QByteArray::fromStdString(*initialStateBase64));
            if (!decoded.isEmpty()) {
                Vst3MemStream restoreStream;
                restoreStream.data.assign(
                    reinterpret_cast<const uint8_t*>(decoded.constData()),
                    reinterpret_cast<const uint8_t*>(decoded.constData()) + decoded.size());
                if (d.vst3Component->setState(&restoreStream) == kVst3ResultOk &&
                    d.vst3Controller) {
                    restoreStream.pos = 0;
                    d.vst3Controller->setComponentState(&restoreStream);
                }
            }
        }

        // Bus setup: query actual counts, try a stereo main-bus arrangement when there is
        // at most one input/output bus, then re-read the effective channel counts before
        // activating buses and starting processing.
        int32_t audioIns = d.vst3Component->getBusCount(0, 0);
        int32_t audioOuts = d.vst3Component->getBusCount(0, 1);
        const int32_t eventIns = d.vst3Component->getBusCount(1, 0);
        d.hasAudioInput = audioIns > 0;
        d.isSynth = (eventIns > 0 && audioOuts > 0);

        int inChannels = 2;
        int outChannels = 2;
        if (audioIns > 0) {
            Vst3BusInfo bi{};
            if (d.vst3Component->getBusInfo(0, 0, 0, bi) == kVst3ResultOk)
                inChannels = std::clamp(bi.channelCount, 1, 16);
        }
        if (audioOuts > 0) {
            Vst3BusInfo bo{};
            if (d.vst3Component->getBusInfo(0, 1, 0, bo) == kVst3ResultOk)
                outChannels = std::clamp(bo.channelCount, 1, 16);
        }
        uint64_t stereoArr = 0x3ULL; // SpeakerArr::kStereo
        if (audioIns <= 1 && audioOuts <= 1) {
            if (audioIns > 0 && audioOuts > 0)
                d.vst3Processor->setBusArrangements(&stereoArr, 1, &stereoArr, 1);
            else if (audioOuts > 0)
                d.vst3Processor->setBusArrangements(nullptr, 0, &stereoArr, 1);
        }
        // Re-read counts: plug-ins may accept/adapt/refuse the requested arrangement.
        if (audioIns > 0) {
            Vst3BusInfo bi{};
            if (d.vst3Component->getBusInfo(0, 0, 0, bi) == kVst3ResultOk && bi.channelCount > 0)
                inChannels = std::clamp(bi.channelCount, 1, 16);
            d.vst3Component->activateBus(0, 0, 0, 1);
        }
        if (audioOuts > 0) {
            Vst3BusInfo bo{};
            if (d.vst3Component->getBusInfo(0, 1, 0, bo) == kVst3ResultOk && bo.channelCount > 0)
                outChannels = std::clamp(bo.channelCount, 1, 16);
            d.vst3Component->activateBus(0, 1, 0, 1);
        }
        if (eventIns > 0) d.vst3Component->activateBus(1, 0, 0, 1);
        d.numInChannels = inChannels;
        d.numOutChannels = outChannels;

        Vst3ProcessSetup setup{};
        setup.processMode = 0;        // kRealtime
        setup.symbolicSampleSize = 0; // kSample32
        setup.maxSamplesPerBlock = d.maxBlock;
        setup.sampleRate = d.sr;
        const Vst3Result setupRes = d.vst3Processor->setupProcessing(setup);
        if (setupRes != kVst3ResultOk) {
            if (outError) *outError = "VST3 setupProcessing failed";
            return nullptr;
        }
        const Vst3Result activeRes = d.vst3Component->setActive(1);
        if (activeRes != kVst3ResultOk) {
            if (outError) *outError = "VST3 setActive failed";
            return nullptr;
        }
        d.vst3ComponentActive = true;
        d.vst3Processor->setProcessing(1);
        d.vst3Processing = true;

        d.isVst3Plugin = true;
        d.allocateBuffers();
        return inst;
    }

    // 2. Fallback: VST 2.4 Entry Point (`VSTPluginMain` or `main`)
    using Vst2MainProc = Vst2AEffect*(RONA_VST2_CALLBACK*)(Vst2HostCallback);
    auto vst2Main = reinterpret_cast<Vst2MainProc>(vstSymbol(mod, "VSTPluginMain"));
#if defined(__APPLE__)
    if (!vst2Main) vst2Main = reinterpret_cast<Vst2MainProc>(vstSymbol(mod, "main_macho"));
#endif
    if (!vst2Main) vst2Main = reinterpret_cast<Vst2MainProc>(vstSymbol(mod, "main"));
    if (!vst2Main) {
        if (outError) *outError = "Plugin is neither a VST3 nor a VST2 plugin";
        return nullptr;
    }

    Vst2AEffect* fx = vst2Main(&Impl::vst2HostCallback);
    if (!fx || fx->magic != kVst2Magic || !fx->dispatcher || !fx->processReplacing) {
        if (outError) *outError = "Invalid VST 2.4 AEffect header";
        return nullptr;
    }
    fx->user = &d;
    d.vst2 = fx;
    d.isVst3Plugin = false;
    d.isSynth = (fx->flags & kEffFlagsIsSynth) != 0;
    d.editorSupported = (fx->flags & kEffFlagsHasEditor) != 0;
    d.numInChannels = std::clamp(fx->numInputs, 2, 16);
    d.numOutChannels = std::clamp(fx->numOutputs, 2, 16);

    for (size_t i = 0; i < d.vst2MidiPool.size(); ++i) {
        d.vst2Events.events[i] = reinterpret_cast<Vst2Event*>(&d.vst2MidiPool[i]);
    }

    fx->dispatcher(fx, kEffOpen, 0, 0, nullptr, 0.0f);
    fx->dispatcher(fx, kEffSetSampleRate, 0, 0, nullptr, static_cast<float>(d.sr));
    fx->dispatcher(fx, kEffSetBlockSize, 0, d.maxBlock, nullptr, 0.0f);
    char nameBuf[128]{};
    if (fx->dispatcher(fx, kEffGetEffectName, 0, 0, nameBuf, 0.0f) && nameBuf[0] != '\0') {
        d.displayName = nameBuf;
    }
    if (initialStateBase64 && !initialStateBase64->empty() &&
        (fx->flags & kEffFlagsProgramChunks)) {
        const QByteArray decoded =
            QByteArray::fromBase64(QByteArray::fromStdString(*initialStateBase64));
        if (!decoded.isEmpty()) {
            fx->dispatcher(fx, kEffSetChunk, 0, decoded.size(),
                           const_cast<char*>(decoded.constData()), 0.0f);
        }
    }
    fx->dispatcher(fx, kEffMainsChanged, 0, 1, nullptr, 0.0f);
    fx->dispatcher(fx, kEffStartProcess, 0, 0, nullptr, 0.0f);

    d.allocateBuffers();
    return inst;
#else
    (void)rawPath;
    (void)sampleRate;
    (void)maxBlockSize;
    if (outError) *outError = "VST hosting is supported on Windows x64 and macOS";
    return nullptr;
#endif
}

void VstPluginInstance::allNotesOff() {
    if (impl_) impl_->pendingAllNotesOff.store(true, std::memory_order_release);
}

void VstPluginInstance::processAudio(const float* inL, const float* inR, float* outL, float* outR,
                                     int frames, const VstMidiNoteEvent* midiEvents,
                                     size_t midiCount, double bpm, double beatPos, bool playing) {
    if (!outL || !outR || frames <= 0) return;
#if defined(_WIN32) || defined(__APPLE__)
    Impl& d = *impl_;
    if (!valid()) {
        std::fill(outL, outL + frames, 0.0f);
        std::fill(outR, outR + frames, 0.0f);
        return;
    }

    const int n = std::min(frames, d.maxBlock);
    if (inL) std::memcpy(d.inPtrs[0], inL, static_cast<size_t>(n) * sizeof(float));
    else std::memset(d.inPtrs[0], 0, static_cast<size_t>(n) * sizeof(float));
    if (inR) std::memcpy(d.inPtrs[1], inR, static_cast<size_t>(n) * sizeof(float));
    else std::memcpy(d.inPtrs[1], d.inPtrs[0], static_cast<size_t>(n) * sizeof(float));
    for (int c = 2; c < d.numInChannels; ++c) {
        std::memset(d.inPtrs[static_cast<size_t>(c)], 0, static_cast<size_t>(n) * sizeof(float));
    }
    for (int c = 0; c < d.numOutChannels; ++c) {
        std::memset(d.outPtrs[static_cast<size_t>(c)], 0, static_cast<size_t>(n) * sizeof(float));
    }

    const bool flushNotes = d.pendingAllNotesOff.exchange(false, std::memory_order_acq_rel);

    if (d.isVst3Plugin && d.vst3Processor) {
        d.vst3InEvents.clear();
        d.vst3OutEvents.clear();
        d.vst3InParams.clear();
        d.vst3OutParams.clear();

        // Drain lock-free UI parameter edits
        for (auto& pe : d.pendingParamEdits) {
            if (pe.ready.exchange(false, std::memory_order_acq_rel)) {
                int32_t qIdx = 0;
                if (auto* q = d.vst3InParams.addParameterData(
                        pe.id.load(std::memory_order_relaxed), qIdx)) {
                    int32_t ptIdx = 0;
                    q->addPoint(0, pe.value.load(std::memory_order_relaxed), ptIdx);
                }
            }
        }

        if (flushNotes) {
            for (int16_t p = 0; p < 128; ++p) {
                Vst3Event ev{};
                ev.busIndex = 0;
                ev.sampleOffset = 0;
                ev.type = 1; // kNoteOffEvent
                ev.noteOff.channel = 0;
                ev.noteOff.pitch = p;
                ev.noteOff.velocity = 0.0f;
                ev.noteOff.noteId = -1;
                d.vst3InEvents.addEvent(ev);
            }
        }

        for (size_t i = 0; i < midiCount; ++i) {
            const VstMidiNoteEvent& me = midiEvents[i];
            const uint8_t high = me.status & 0xF0u;
            const int16_t ch = static_cast<int16_t>(me.status & 0x0Fu);
            Vst3Event ev{};
            ev.busIndex = 0;
            ev.sampleOffset = static_cast<int32_t>(std::min<uint32_t>(me.sampleOffset, static_cast<uint32_t>(n - 1)));
            ev.ppqPosition = beatPos;
            if (high == 0x90u && me.data2 > 0) {
                ev.type = 0; // kNoteOnEvent
                ev.noteOn.channel = ch;
                ev.noteOn.pitch = static_cast<int16_t>(me.data1 & 0x7Fu);
                ev.noteOn.velocity = static_cast<float>(me.data2) / 127.0f;
                ev.noteOn.noteId = -1;
                d.vst3InEvents.addEvent(ev);
            } else if (high == 0x80u || (high == 0x90u && me.data2 == 0)) {
                ev.type = 1; // kNoteOffEvent
                ev.noteOff.channel = ch;
                ev.noteOff.pitch = static_cast<int16_t>(me.data1 & 0x7Fu);
                ev.noteOff.velocity = 0.0f;
                ev.noteOff.noteId = -1;
                d.vst3InEvents.addEvent(ev);
            }
        }

        // kPlaying (1<<1) | kTempoValid (1<<10) | kProjectTimeMusicValid (1<<9) | kTimeSigValid (1<<13)
        d.vst3Context.state = (playing ? (1u << 1) : 0u) | (1u << 9) | (1u << 10) | (1u << 13);
        d.vst3Context.sampleRate = d.sr;
        d.vst3Context.projectTimeSamples = d.totalSamplesProcessed;
        d.vst3Context.projectTimeMusic = beatPos;
        d.vst3Context.barPositionMusic = std::floor(beatPos / 4.0) * 4.0;
        d.vst3Context.tempo = bpm > 1.0 ? bpm : 120.0;
        d.vst3Context.timeSigNumerator = 4;
        d.vst3Context.timeSigDenominator = 4;

        Vst3AudioBusBuffers inBus{};
        inBus.numChannels = d.numInChannels;
        inBus.channelBuffers32 = d.inPtrs.data();

        Vst3AudioBusBuffers outBus{};
        outBus.numChannels = d.numOutChannels;
        outBus.channelBuffers32 = d.outPtrs.data();

        Vst3ProcessData data{};
        data.processMode = 0;
        data.symbolicSampleSize = 0;
        data.numSamples = n;
        data.numInputs = d.hasAudioInput ? 1 : 0;
        data.numOutputs = 1;
        data.inputs = data.numInputs > 0 ? &inBus : nullptr;
        data.outputs = &outBus;
        data.inputParameterChanges = &d.vst3InParams;
        data.outputParameterChanges = &d.vst3OutParams;
        data.inputEvents = &d.vst3InEvents;
        data.outputEvents = &d.vst3OutEvents;
        data.processContext = &d.vst3Context;

        d.vst3Processor->process(data);
        d.totalSamplesProcessed += n;
    } else if (d.vst2) {
        d.vst2Time.samplePos = static_cast<double>(d.totalSamplesProcessed);
        d.vst2Time.sampleRate = d.sr;
        d.vst2Time.ppqPos = beatPos;
        d.vst2Time.tempo = bpm > 1.0 ? bpm : 120.0;
        // kVstTransportPlaying (1<<1) | kVstPpqPosValid (1<<9) | kVstTempoValid (1<<10)
        d.vst2Time.flags = (playing ? (1 << 1) : 0) | (1 << 9) | (1 << 10);

        int32_t evCount = 0;
        if (flushNotes) {
            Vst2MidiEvent& cc = d.vst2MidiPool[0];
            cc = Vst2MidiEvent{};
            cc.type = 1;
            cc.byteSize = sizeof(Vst2MidiEvent);
            cc.midiData[0] = static_cast<char>(0xB0);
            cc.midiData[1] = static_cast<char>(123); // All Notes Off CC
            cc.midiData[2] = 0;
            evCount = 1;
        }
        for (size_t i = 0; i < midiCount && evCount < 256; ++i) {
            const VstMidiNoteEvent& me = midiEvents[i];
            Vst2MidiEvent& dst = d.vst2MidiPool[static_cast<size_t>(evCount++)];
            dst = Vst2MidiEvent{};
            dst.type = 1;
            dst.byteSize = sizeof(Vst2MidiEvent);
            dst.deltaFrames = static_cast<int32_t>(
                std::min<uint32_t>(me.sampleOffset, static_cast<uint32_t>(n - 1)));
            dst.midiData[0] = static_cast<char>(me.status);
            dst.midiData[1] = static_cast<char>(me.data1 & 0x7Fu);
            dst.midiData[2] = static_cast<char>(me.data2 & 0x7Fu);
        }
        if (evCount > 0) {
            d.vst2Events.numEvents = evCount;
            d.vst2->dispatcher(d.vst2, kEffProcessEvents, 0, 0, &d.vst2Events, 0.0f);
        }
        d.vst2->processReplacing(d.vst2, d.inPtrs.data(), d.outPtrs.data(), n);
        d.totalSamplesProcessed += n;
    }

    std::memcpy(outL, d.outPtrs[0], static_cast<size_t>(n) * sizeof(float));
    std::memcpy(outR, d.numOutChannels > 1 ? d.outPtrs[1] : d.outPtrs[0],
                static_cast<size_t>(n) * sizeof(float));
    if (n < frames) {
        std::fill(outL + n, outL + frames, 0.0f);
        std::fill(outR + n, outR + frames, 0.0f);
    }
#else
    (void)inL;
    (void)inR;
    (void)midiEvents;
    (void)midiCount;
    (void)bpm;
    (void)beatPos;
    (void)playing;
    std::fill(outL, outL + frames, 0.0f);
    std::fill(outR, outR + frames, 0.0f);
#endif
}

std::vector<VstParamInfo> VstPluginInstance::parameters() const {
    std::vector<VstParamInfo> out;
#if defined(_WIN32) || defined(__APPLE__)
    const Impl& d = *impl_;
    if (d.isVst3Plugin && d.vst3Controller) {
        const int32_t count = std::min<int32_t>(d.vst3Controller->getParameterCount(), 64);
        out.reserve(static_cast<size_t>(std::max(0, count)));
        for (int32_t i = 0; i < count; ++i) {
            Vst3ParameterInfo info{};
            if (d.vst3Controller->getParameterInfo(i, info) == kVst3ResultOk) {
                VstParamInfo pi;
                pi.id = info.id;
                pi.name = utf16ToUtf8(info.title);
                pi.value = static_cast<float>(d.vst3Controller->getParamNormalized(info.id));
                out.push_back(std::move(pi));
            }
        }
    } else if (d.vst2) {
        const int32_t count = std::min<int32_t>(d.vst2->numParams, 64);
        out.reserve(static_cast<size_t>(std::max(0, count)));
        for (int32_t i = 0; i < count; ++i) {
            char buf[64]{};
            d.vst2->dispatcher(d.vst2, kEffGetParamName, i, 0, buf, 0.0f);
            VstParamInfo pi;
            pi.id = static_cast<uint32_t>(i);
            pi.name = buf[0] ? std::string(buf) : ("Param " + std::to_string(i + 1));
            pi.value = d.vst2->getParameter ? d.vst2->getParameter(d.vst2, i) : 0.0f;
            out.push_back(std::move(pi));
        }
    }
#endif
    return out;
}

float VstPluginInstance::getParameter(uint32_t id) const {
#if defined(_WIN32) || defined(__APPLE__)
    const Impl& d = *impl_;
    if (d.isVst3Plugin && d.vst3Controller)
        return static_cast<float>(d.vst3Controller->getParamNormalized(id));
    if (d.vst2 && d.vst2->getParameter && static_cast<int32_t>(id) < d.vst2->numParams)
        return d.vst2->getParameter(d.vst2, static_cast<int32_t>(id));
#else
    (void)id;
#endif
    return 0.0f;
}

void VstPluginInstance::setParameter(uint32_t id, float normalizedValue) {
    const float clamped = std::clamp(normalizedValue, 0.0f, 1.0f);
#if defined(_WIN32) || defined(__APPLE__)
    Impl& d = *impl_;
    if (d.isVst3Plugin && d.vst3Controller) {
        d.vst3Controller->setParamNormalized(id, clamped);
        d.queueParamEdit(id, clamped);
    } else if (d.vst2 && d.vst2->setParameter && static_cast<int32_t>(id) < d.vst2->numParams) {
        d.vst2->setParameter(d.vst2, static_cast<int32_t>(id), clamped);
    }
#else
    (void)id;
    (void)clamped;
#endif
}

std::string VstPluginInstance::saveStateBase64() const {
#if defined(_WIN32) || defined(__APPLE__)
    const Impl& d = *impl_;
    if (d.isVst3Plugin && d.vst3Component) {
        Vst3MemStream compStream;
        if (d.vst3Component->getState(&compStream) == kVst3ResultOk && !compStream.data.empty()) {
            const QByteArray raw(reinterpret_cast<const char*>(compStream.data.data()),
                                 static_cast<qsizetype>(compStream.data.size()));
            return raw.toBase64().toStdString();
        }
    } else if (d.vst2 && (d.vst2->flags & kEffFlagsProgramChunks)) {
        void* chunkPtr = nullptr;
        const intptr_t bytes = d.vst2->dispatcher(d.vst2, kEffGetChunk, 0, 0, &chunkPtr, 0.0f);
        if (bytes > 0 && chunkPtr) {
            const QByteArray raw(static_cast<const char*>(chunkPtr), static_cast<qsizetype>(bytes));
            return raw.toBase64().toStdString();
        }
    }
#endif
    return {};
}

bool VstPluginInstance::loadStateBase64(const std::string& base64State) {
    if (base64State.empty()) return false;
#if defined(_WIN32) || defined(__APPLE__)
    const QByteArray decoded = QByteArray::fromBase64(QByteArray::fromStdString(base64State));
    if (decoded.isEmpty()) return false;
    Impl& d = *impl_;
    if (d.isVst3Plugin && d.vst3Component) {
        Vst3MemStream stream;
        stream.data.assign(reinterpret_cast<const uint8_t*>(decoded.constData()),
                           reinterpret_cast<const uint8_t*>(decoded.constData()) + decoded.size());
        const bool ok = (d.vst3Component->setState(&stream) == kVst3ResultOk);
        if (ok && d.vst3Controller) {
            stream.pos = 0;
            d.vst3Controller->setComponentState(&stream);
        }
        return ok;
    } else if (d.vst2 && (d.vst2->flags & kEffFlagsProgramChunks)) {
        // VST 2.4 has no meaningful success return for effSetChunk (the SDK's AudioEffect
        // base class returns 0 after calling setChunk); do not report a restored state as
        // failed just because the plugin returned 0.
        d.vst2->dispatcher(d.vst2, kEffSetChunk, 0, decoded.size(),
                           const_cast<char*>(decoded.constData()), 0.0f);
        return true;
    }
#endif
    return false;
}

bool VstPluginInstance::attachEditorToHwnd(void* hwnd, int& outWidth, int& outHeight) {
    outWidth = 800;
    outHeight = 520;
#if defined(_WIN32) || defined(__APPLE__)
    if (!hwnd || !hasEditor()) return false;
    Impl& d = *impl_;
    if (d.isVst3Plugin && d.vst3Controller) {
        if (d.vst3View) {
            d.vst3View->setFrame(nullptr);
            d.vst3View->removed();
            d.vst3View->release();
            d.vst3View = nullptr;
        }
        d.vst3View = d.vst3Controller->createView("editor");
        if (!d.vst3View) return false;
        if (d.vst3View->isPlatformTypeSupported(kEditorPlatformType) != kVst3ResultOk) {
            d.vst3View->release();
            d.vst3View = nullptr;
            return false;
        }
        d.vst3View->setFrame(&d);
        Vst3ViewRect rect{};
        if (d.vst3View->getSize(&rect) == kVst3ResultOk) {
            outWidth = std::clamp(static_cast<int>(rect.right - rect.left), 200, 2560);
            outHeight = std::clamp(static_cast<int>(rect.bottom - rect.top), 120, 1600);
        }
        if (d.vst3View->attached(hwnd, kEditorPlatformType) != kVst3ResultOk) {
            d.vst3View->setFrame(nullptr);
            d.vst3View->release();
            d.vst3View = nullptr;
            return false;
        }
        if (d.vst3View->getSize(&rect) == kVst3ResultOk) {
            outWidth = std::clamp(static_cast<int>(rect.right - rect.left), 200, 2560);
            outHeight = std::clamp(static_cast<int>(rect.bottom - rect.top), 120, 1600);
        }
        return true;
    }
    if (d.vst2 && d.editorSupported) {
        Vst2ERect* erect = nullptr;
        d.vst2->dispatcher(d.vst2, kEffEditGetRect, 0, 0, &erect, 0.0f);
        if (erect) {
            outWidth = std::clamp(static_cast<int>(erect->right - erect->left), 200, 2560);
            outHeight = std::clamp(static_cast<int>(erect->bottom - erect->top), 120, 1600);
        }
        d.vst2->dispatcher(d.vst2, kEffEditOpen, 0, 0, hwnd, 0.0f);
        erect = nullptr;
        d.vst2->dispatcher(d.vst2, kEffEditGetRect, 0, 0, &erect, 0.0f);
        if (erect) {
            outWidth = std::clamp(static_cast<int>(erect->right - erect->left), 200, 2560);
            outHeight = std::clamp(static_cast<int>(erect->bottom - erect->top), 120, 1600);
        }
        return true;
    }
    return false;
#else
    (void)hwnd;
    return false;
#endif
}

void VstPluginInstance::detachEditor() {
#if defined(_WIN32) || defined(__APPLE__)
    Impl& d = *impl_;
    d.hostDialogWidget.clear();
    d.activeEditorDialog.clear();
    if (d.vst3View) {
        d.vst3View->setFrame(nullptr);
        d.vst3View->removed();
        d.vst3View->release();
        d.vst3View = nullptr;
    } else if (d.vst2 && d.editorSupported) {
        d.vst2->dispatcher(d.vst2, kEffEditClose, 0, 0, nullptr, 0.0f);
    }
#endif
}

void VstPluginInstance::editorIdle() {
#if defined(_WIN32) || defined(__APPLE__)
    Impl& d = *impl_;
    if (d.vst2 && d.editorSupported) {
        d.vst2->dispatcher(d.vst2, kEffEditIdle, 0, 0, nullptr, 0.0f);
    }
#endif
}

// ============================================================================
// VstHostManager (Scanner & Floating Native HWND Editor Window)
// ============================================================================

namespace {

class VstEditorDialog final : public QDialog {
public:
    VstEditorDialog(std::shared_ptr<VstPluginInstance> plugin, const QString& title,
                    QWidget* hostContainer, QWidget* parent, std::function<void()> onClosed)
        : QDialog(parent),
          plugin_(std::move(plugin)),
          container_(hostContainer),
          onClosed_(std::move(onClosed)) {
        setWindowTitle(title);
        setAttribute(Qt::WA_DeleteOnClose, true);
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(container_);

        idleTimer_ = new QTimer(this);
        connect(idleTimer_, &QTimer::timeout, this, [this] {
            if (plugin_) plugin_->editorIdle();
        });
        idleTimer_->start(33);
    }

    ~VstEditorDialog() override {
        if (onClosed_) {
            auto cb = std::move(onClosed_);
            cb();
        }
        if (plugin_) plugin_->detachEditor();
    }

protected:
    void closeEvent(QCloseEvent* e) override {
        if (idleTimer_) idleTimer_->stop();
        if (onClosed_) {
            auto cb = std::move(onClosed_);
            cb();
        }
        if (plugin_) {
            plugin_->detachEditor();
            plugin_.reset();
        }
        QDialog::closeEvent(e);
    }

private:
    std::shared_ptr<VstPluginInstance> plugin_;
    QWidget* container_ = nullptr;
    QTimer* idleTimer_ = nullptr;
    std::function<void()> onClosed_;
};

} // namespace

VstHostManager& VstHostManager::instance() {
    static VstHostManager mgr;
    return mgr;
}

std::vector<VstScannedPlugin> VstHostManager::availablePlugins(bool rescan) {
    static std::mutex sMutex;
    static bool sScanned = false;
    static std::vector<VstScannedPlugin> sCached;

    std::lock_guard<std::mutex> lock(sMutex);
    if (sScanned && !rescan) return sCached;

    sCached.clear();
#if defined(_WIN32)
    std::vector<std::pair<fs::path, bool>> searchDirs = {
        {fs::path("C:/Program Files/Common Files/VST3"), true},
        {fs::path("C:/Program Files/Common Files/Steinberg/VST3"), true},
        {fs::path("C:/Program Files/VSTPlugins"), false},
        {fs::path("C:/Program Files/Steinberg/VSTPlugins"), false},
    };
    if (const char* appData = std::getenv("APPDATA"); appData && *appData) {
        searchDirs.emplace_back(fs::path(appData) / "VST3", true);
    }
#elif defined(__APPLE__)
    std::vector<std::pair<fs::path, bool>> searchDirs = {
        {fs::path("/Library/Audio/Plug-Ins/VST3"), true},
        {fs::path("/Library/Audio/Plug-Ins/VST"), false},
        {fs::path("/usr/local/lib/vst3"), true},
        {fs::path("/opt/homebrew/lib/vst3"), true},
    };
    if (const char* home = std::getenv("HOME"); home && *home) {
        searchDirs.emplace_back(fs::path(home) / "Library" / "Audio" / "Plug-Ins" / "VST3",
                                true);
        searchDirs.emplace_back(fs::path(home) / "Library" / "Audio" / "Plug-Ins" / "VST",
                                false);
    }
#endif
#if defined(_WIN32) || defined(__APPLE__)
    for (const auto& [dir, vst3Dir] : searchDirs) {
        std::error_code ec;
        if (!fs::is_directory(dir, ec)) continue;
        for (auto it = fs::recursive_directory_iterator(
                 dir, fs::directory_options::skip_permission_denied, ec);
             it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (ec) break;
            const fs::path p = it->path();
            std::string ext = pathToUtf8(p.extension());
            std::transform(ext.begin(), ext.end(), ext.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
#if defined(_WIN32)
            const bool vst2Match = ext == ".dll";
#else
            const bool vst2Match = ext == ".vst";
#endif
            if (vst3Dir && ext == ".vst3") {
                VstScannedPlugin entry;
                entry.name = pathToUtf8(p.stem());
                entry.path = pathToUtf8(p);
                entry.isVst3 = true;
                sCached.push_back(std::move(entry));
                if (it->is_directory(ec)) it.disable_recursion_pending();
            } else if (!vst3Dir && vst2Match) {
                VstScannedPlugin entry;
                entry.name = pathToUtf8(p.stem());
                entry.path = pathToUtf8(p);
                entry.isVst3 = false;
                sCached.push_back(std::move(entry));
                if (it->is_directory(ec)) it.disable_recursion_pending();
            }
            if (sCached.size() >= 512) break;
        }
    }
#endif
    std::sort(sCached.begin(), sCached.end(),
              [](const VstScannedPlugin& a, const VstScannedPlugin& b) {
                  return a.name < b.name;
              });
    sScanned = true;
    return sCached;
}

QDialog* VstHostManager::openEditorWindow(const std::shared_ptr<VstPluginInstance>& plugin,
                                          const std::string& titlePrefix, QWidget* parent,
                                          std::function<void()> onClosed) {
#if defined(_WIN32) || defined(__APPLE__)
    if (!plugin || !plugin->valid() || !plugin->hasEditor()) return nullptr;
    if (plugin->impl_->activeEditorDialog) {
        QDialog* existing = plugin->impl_->activeEditorDialog.data();
        existing->show();
        existing->raise();
        existing->activateWindow();
        return existing;
    }

    auto* hostSurface = new QWidget();
    hostSurface->setAttribute(Qt::WA_NativeWindow, true);
    hostSurface->resize(800, 520);

    const QString winTitle = QString::fromStdString(
        titlePrefix.empty() ? plugin->name() : (titlePrefix + " — " + plugin->name()));
    auto* dlg = new VstEditorDialog(plugin, winTitle, hostSurface, parent, std::move(onClosed));
    plugin->impl_->hostDialogWidget = hostSurface;
    plugin->impl_->activeEditorDialog = dlg;
    void* hwnd = reinterpret_cast<void*>(hostSurface->winId());

    int w = 800, h = 520;
    if (!plugin->attachEditorToHwnd(hwnd, w, h)) {
        plugin->impl_->hostDialogWidget.clear();
        plugin->impl_->activeEditorDialog.clear();
        delete dlg;
        return nullptr;
    }
    hostSurface->setFixedSize(w, h);
    dlg->adjustSize();
    dlg->show();
    dlg->raise();
    dlg->activateWindow();
    return dlg;
#else
    (void)plugin;
    (void)titlePrefix;
    (void)parent;
    (void)onClosed;
    return nullptr;
#endif
}

} // namespace rona
