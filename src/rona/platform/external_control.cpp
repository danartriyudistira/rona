#include "rona/platform/external_control.h"

#include <QByteArray>
#include <QHostAddress>
#include <QUdpSocket>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdlib>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace rona {

struct ExternalControlHub::Impl {
    std::array<std::array<std::atomic<uint8_t>, 128>, 16> midiCc{};
    std::array<std::atomic<uint8_t>, 512> dmx{};

    std::atomic<uint64_t> lastCcEpoch{0};
    std::atomic<uint32_t> lastCcPacked{0}; // ch | (cc << 8) | (val << 16)

    mutable std::mutex oscMutex;
    std::unordered_map<std::string, float> oscValues;
    std::string latestOscAddr;
    std::atomic<uint64_t> lastOscEp{0};

    QUdpSocket* oscSocket = nullptr;
    QUdpSocket* dmxSocket = nullptr;
    bool started = false;

    Impl() {
        for (auto& ch : midiCc) {
            for (auto& v : ch) v.store(0, std::memory_order_relaxed);
        }
        for (auto& d : dmx) d.store(0, std::memory_order_relaxed);
    }
};

ExternalControlHub::ExternalControlHub() : impl_(new Impl()) {}
ExternalControlHub::~ExternalControlHub() {
    stop();
    delete impl_;
    impl_ = nullptr;
}

ExternalControlHub& ExternalControlHub::instance() {
    static ExternalControlHub hub;
    return hub;
}

void ExternalControlHub::start() {
    core::setExternalControlResolver(&ExternalControlHub::resolve);
    if (impl_->started) return;
    impl_->started = true;

    // Default 7001 so Resolume Arena can own its standard OSC input port 7000 on the same
    // machine. Override with RONA_OSC_PORT when a different listener port is needed.
    int oscPort = 7001;
    if (const char* envOsc = std::getenv("RONA_OSC_PORT")) {
        const int parsed = std::atoi(envOsc);
        if (parsed > 0 && parsed < 65536) oscPort = parsed;
    }
    impl_->oscSocket = new QUdpSocket();
    if (impl_->oscSocket->bind(QHostAddress::AnyIPv4, static_cast<quint16>(oscPort),
                               QUdpSocket::ShareAddress | QUdpSocket::ReuseAddressHint)) {
        QObject::connect(impl_->oscSocket, &QUdpSocket::readyRead, [this] {
            while (impl_->oscSocket && impl_->oscSocket->hasPendingDatagrams()) {
                QByteArray datagram;
                datagram.resize(static_cast<qsizetype>(impl_->oscSocket->pendingDatagramSize()));
                impl_->oscSocket->readDatagram(datagram.data(), datagram.size());
                std::vector<std::pair<std::string, float>> msgs;
                if (core::parseOscPacket(reinterpret_cast<const uint8_t*>(datagram.constData()),
                                         static_cast<size_t>(datagram.size()), msgs)) {
                    for (const auto& [addr, val] : msgs) {
                        pushOscValue(addr, val);
                    }
                }
            }
        });
    }

    int dmxPort = 6454;
    if (const char* envDmx = std::getenv("RONA_DMX_PORT")) {
        const int parsed = std::atoi(envDmx);
        if (parsed > 0 && parsed < 65536) dmxPort = parsed;
    }
    impl_->dmxSocket = new QUdpSocket();
    if (impl_->dmxSocket->bind(QHostAddress::AnyIPv4, static_cast<quint16>(dmxPort),
                               QUdpSocket::ShareAddress | QUdpSocket::ReuseAddressHint)) {
        QObject::connect(impl_->dmxSocket, &QUdpSocket::readyRead, [this] {
            while (impl_->dmxSocket && impl_->dmxSocket->hasPendingDatagrams()) {
                QByteArray datagram;
                datagram.resize(static_cast<qsizetype>(impl_->dmxSocket->pendingDatagramSize()));
                impl_->dmxSocket->readDatagram(datagram.data(), datagram.size());
                uint16_t universe = 0;
                const uint8_t* chData = nullptr;
                size_t chCount = 0;
                if (core::parseArtNetDmxPacket(
                        reinterpret_cast<const uint8_t*>(datagram.constData()),
                        static_cast<size_t>(datagram.size()), universe, chData, chCount)) {
                    if (universe == 0 && chData) {
                        for (size_t i = 0; i < chCount && i < 512; ++i) {
                            impl_->dmx[i].store(chData[i], std::memory_order_relaxed);
                        }
                    }
                }
            }
        });
    }
}

void ExternalControlHub::stop() {
    if (!impl_) return;
    delete impl_->oscSocket;
    impl_->oscSocket = nullptr;
    delete impl_->dmxSocket;
    impl_->dmxSocket = nullptr;
    impl_->started = false;
}

void ExternalControlHub::pushMidiCc(int channel, int cc, int val7) {
    channel = std::clamp(channel, 0, 15);
    cc = std::clamp(cc, 0, 127);
    val7 = std::clamp(val7, 0, 127);
    impl_->midiCc[static_cast<size_t>(channel)][static_cast<size_t>(cc)].store(
        static_cast<uint8_t>(val7), std::memory_order_relaxed);
    const uint32_t packed = static_cast<uint32_t>(channel) |
                            (static_cast<uint32_t>(cc) << 8) |
                            (static_cast<uint32_t>(val7) << 16);
    impl_->lastCcPacked.store(packed, std::memory_order_relaxed);
    impl_->lastCcEpoch.fetch_add(1, std::memory_order_release);
}

void ExternalControlHub::pushOscValue(const std::string& address, float value) {
    if (address.empty()) return;
    std::lock_guard<std::mutex> lock(impl_->oscMutex);
    impl_->oscValues[address] = value;
    impl_->latestOscAddr = address;
    impl_->lastOscEp.fetch_add(1, std::memory_order_release);
}

void ExternalControlHub::pushDmxChannel(int channel1Based, uint8_t byteVal) {
    const int idx = std::clamp(channel1Based - 1, 0, 511);
    impl_->dmx[static_cast<size_t>(idx)].store(byteVal, std::memory_order_relaxed);
}

uint64_t ExternalControlHub::lastMidiCcEpoch() const {
    return impl_->lastCcEpoch.load(std::memory_order_acquire);
}

bool ExternalControlHub::lastMidiCc(int& outChannel0Based, int& outCc, int& outVal7) const {
    if (lastMidiCcEpoch() == 0) return false;
    const uint32_t p = impl_->lastCcPacked.load(std::memory_order_relaxed);
    outChannel0Based = static_cast<int>(p & 0x0Fu);
    outCc = static_cast<int>((p >> 8) & 0x7Fu);
    outVal7 = static_cast<int>((p >> 16) & 0x7Fu);
    return true;
}

uint64_t ExternalControlHub::lastOscEpoch() const {
    return impl_->lastOscEp.load(std::memory_order_acquire);
}

std::string ExternalControlHub::lastOscAddress() const {
    std::lock_guard<std::mutex> lock(impl_->oscMutex);
    return impl_->latestOscAddr;
}

float ExternalControlHub::midiCcNormalized(int channel0Based, int cc) const {
    const int ch = std::clamp(channel0Based, 0, 15);
    const int c = std::clamp(cc, 0, 127);
    const uint8_t raw = impl_->midiCc[static_cast<size_t>(ch)][static_cast<size_t>(c)].load(
        std::memory_order_relaxed);
    return static_cast<float>(raw) / 127.0f;
}

float ExternalControlHub::oscNormalized(const std::string& address) const {
    if (address.empty()) return 0.0f;
    std::lock_guard<std::mutex> lock(impl_->oscMutex);
    const auto it = impl_->oscValues.find(address);
    return it != impl_->oscValues.end() ? std::clamp(it->second, 0.0f, 1.0f) : 0.0f;
}

float ExternalControlHub::dmxNormalized(int channel1Based) const {
    const int idx = std::clamp(channel1Based - 1, 0, 511);
    const uint8_t raw = impl_->dmx[static_cast<size_t>(idx)].load(std::memory_order_relaxed);
    return static_cast<float>(raw) / 255.0f;
}

float ExternalControlHub::resolve(const core::ModConfig& config) {
    const ExternalControlHub& hub = instance();
    switch (config.external) {
    case core::ExternalKind::Midi:
        return hub.midiCcNormalized(config.midiChannel, config.midiCc);
    case core::ExternalKind::Osc:
        return hub.oscNormalized(config.oscAddress);
    case core::ExternalKind::Dmx:
        return hub.dmxNormalized(config.dmxChannel);
    }
    return 0.0f;
}

} // namespace rona
