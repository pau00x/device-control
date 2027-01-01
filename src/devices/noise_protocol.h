#pragma once
// Noise control of headphones: how each brand tells the mode it is in and how it is asked for another one.
// Kept independent of Win32, over a Link that sends and receives bytes, so every brand can be tested without its headphones.
//
// A mode is only changed when the user picks it. What else travels in the same message (level of cancelling or of ambient
// sound, focus on voice...) is read first and sent back as it was.
//
// Written from the protocol facts published by Gadgetbridge (Sony, Nothing, Huawei, Bose QC35 and 700, Sennheiser, Jabra,
// OPPO / realme, SoundPEATS, EarFun, UGREEN, Moondrop, 1MORE, Haylou), GalaxyBudsClient (Samsung), OpenSCQ30 (Soundcore) and
// bosectl (Bose QC45 and later). None of their code is used.
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "drivers/galaxy_buds_protocol.h"
#include "drivers/huawei_freebuds_protocol.h"
#include "drivers/nothing_ear_protocol.h"
#include "drivers/sony_headphones_protocol.h"
#include "drivers/soundcore_protocol.h"
#include "noise_control.h"

namespace noise {

using Byte = std::uint8_t;
using Bytes = std::vector<Byte>;

struct Link {
    virtual ~Link() = default;
    virtual bool Send(const Bytes& data) = 0;
    virtual bool Receive(Bytes& data, int ms) = 0;  // adds what arrives within that time; false if nothing did
};

// What a brand needs. `strength`: the level of cancelling last seen, for those that lose it when cancelling is off; 0 if unknown.
struct Headphones {
    virtual ~Headphones() = default;
    virtual bool Read(Link& link, State& state, int& strength) = 0;
    enum class Written { No, Asked, Confirmed, Reconnect };  // Reconnect: they only tell their mode when connecting
    virtual Written Write(Link& link, unsigned mode, int strength) = 0;
};

// Receives until `found(buffer)` is true.
template <typename Found>
bool Await(Link& link, Bytes& buffer, int ms, Found found) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    for (;;) {
        if (found(buffer)) return true;
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(end - std::chrono::steady_clock::now()).count();
        if (left <= 0 || buffer.size() > 16384 || !link.Receive(buffer, (int)left)) return false;
    }
}

template <typename Found>
bool Ask(Link& link, const Bytes& request, int ms, Found found) {
    Bytes buffer;
    return link.Send(request) && Await(link, buffer, ms, found);
}

// ---- Sony ---------------------------------------------------------------------------------------------------
// v1: 66 02 -> 67 02 [on] [kind] [nc or ambient] [..] [focus] [level]; set with 68 02 [00 | 11] ...
// v2: 66 [15 | 17 | 22] -> 67 [same] 01 [on] [0 cancelling, 1 ambient] ([wind]) [focus] [level]; set with 68 and the same.
class Sony : public Headphones {
public:
    bool Read(Link& link, State& state, int&) override {
        if (!version_) {
            Bytes info;
            if (!Query(link, { 0x00, 0x00 }, 0x01, -1, info)) return false;
            version_ = info.size() >= 8 ? 2 : 1;
        }
        if (version_ == 1) {
            if (!Query(link, { 0x66, 0x02 }, 0x67, 0x02, last_) || last_.size() < 8) return false;
            const bool ambient = last_[4] == 0;
            state = { Off | Transparency | Cancelling, last_[2] == 0 ? Off : ambient ? Transparency : Cancelling };
            return true;
        }
        for (Byte kind : { (Byte)0x17, (Byte)0x15, (Byte)0x22 }) {
            if (kind_ && kind != kind_) continue;
            if (!Query(link, { 0x66, kind }, 0x67, kind, last_) || last_.size() < (kind == 0x22 ? 6u : 7u)) continue;
            kind_ = kind;
            const bool only = kind == 0x22;  // no cancelling
            state.modes = Off | Transparency | (only ? 0u : Cancelling);
            state.mode = last_[3] == 0 ? Off : only || last_[4] != 0 ? Transparency : Cancelling;
            return true;
        }
        return false;
    }
    Written Write(Link& link, unsigned mode, int) override {
        Bytes set = last_;
        set[0] = 0x68;
        const bool ambient = mode == Transparency;
        if (version_ == 1) {
            set.resize(8);
            set[2] = mode == Off ? 0x00 : 0x11;
            if (mode != Off) set[4] = ambient ? 0 : set[3] == 0x02 ? 2 : 1;
            set[5] = 0x01;
        } else {
            set[2] = 0x01;
            set[3] = mode != Off;
            if (kind_ != 0x22 && mode != Off) set[4] = ambient;
            if (kind_ == 0x17 && set.size() > 7) set[5] = 0x02;  // cancelling without the wind mode
        }
        if (ambient && set.back() == 0) set.back() = 20;  // ambient sound at zero would not be heard
        return link.Send(SonyMdr::Encode(SonyMdr::kTypeCommand, seq_, set)) ? Written::Asked : Written::No;
    }

private:
    bool Query(Link& link, const Bytes& ask, Byte reply, int kind, Bytes& out) {
        if (!link.Send(SonyMdr::Encode(SonyMdr::kTypeCommand, seq_, ask))) return false;
        return Await(link, buffer_, 1200, [&](Bytes& buffer) {
            SonyMdr::Message m;
            while (SonyMdr::TakeMessage(buffer, m)) {
                if (m.type == SonyMdr::kTypeAck) {
                    seq_ = m.seq;
                    continue;
                }
                if (m.type != SonyMdr::kTypeCommand) continue;
                link.Send(SonyMdr::Encode(SonyMdr::kTypeAck, (Byte)(1 - m.seq), {}));
                if (m.payload.empty() || m.payload[0] != reply || (kind >= 0 && (m.payload.size() < 2 || m.payload[1] != kind))) continue;
                out = m.payload;
                return true;
            }
            return false;
        });
    }
    int version_ = 0;
    Byte kind_ = 0, seq_ = 0;
    Bytes last_, buffer_;
};

// ---- Samsung ------------------------------------------------------------------------------------------------
// They send their whole state (61) when the link opens, and nothing makes them repeat it.
class Galaxy : public Headphones {
public:
    enum class Kind { Modes, Adaptive, Live, Ambient, First };  // First: the original Galaxy Buds, with their own framing
    explicit Galaxy(Kind kind) : kind_(kind) {}
    bool Read(Link& link, State& state, int&) override {
        Bytes buffer;
        const std::size_t at = kind_ == Kind::Ambient ? 8 : kind_ == Kind::First ? 7 : 12;
        return Await(link, buffer, 3000, [&](Bytes& b) {
            return Frames(b, [&](Byte id, const Byte* p, std::size_t n) {
                if (id != 0x61 || n <= at || p[at] > 3) return false;
                const Byte v = p[at];
                if (kind_ == Kind::Live) state = { Off | Cancelling, v ? Cancelling : Off };
                else if (kind_ == Kind::Ambient || kind_ == Kind::First) state = { Off | Transparency, v ? Transparency : Off };
                else state = { Off | Transparency | Cancelling | (kind_ == Kind::Adaptive ? Adaptive : 0u), v == 0 ? Off : v == 1 ? Cancelling : v == 2 ? Transparency : Adaptive };
                return true;
            });
        });
    }
    Written Write(Link& link, unsigned mode, int) override {
        const Byte id = kind_ == Kind::Live ? 0x98 : kind_ == Kind::Ambient || kind_ == Kind::First ? 0x80 : 0x78;
        const Byte value = id != 0x78 ? mode != Off : mode == Cancelling ? 1 : mode == Transparency ? 2 : mode == Adaptive ? 3 : 0;
        const Byte body[] = { id, value };
        const std::uint16_t crc = GalaxyBuds::Crc16(body, 2);
        const Byte low = (Byte)crc, high = (Byte)(crc >> 8);
        const Bytes frame = kind_ == Kind::First ? Bytes{ 0xFE, 0x00, 4, id, value, low, high, 0xEE } : Bytes{ 0xFD, 4, 0, id, value, low, high, 0xDD };
        const bool taken = Ask(link, frame, 1500, [&](Bytes& b) {
            return Frames(b, [&](Byte got, const Byte* p, std::size_t n) { return got == 0x42 && n >= 1 && p[0] == id; });
        });
        return taken ? Written::Confirmed : Written::Reconnect;
    }

private:
    template <typename Take>
    bool Frames(const Bytes& b, Take take) const {
        const bool first = kind_ == Kind::First;
        for (std::size_t i = 0; i + 7 <= b.size(); i++) {
            if (b[i] != (first ? 0xFE : 0xFD)) continue;
            const std::size_t size = first ? b[i + 2] : (b[i + 1] | b[i + 2] << 8) & 0x3FF;
            if (size < 3 || i + 3 + size >= b.size() || b[i + 3 + size] != (first ? 0xEE : 0xDD)) continue;
            const Byte* body = &b[i + 3];
            if (GalaxyBuds::Crc16(body, size - 2) != (body[size - 2] | body[size - 1] << 8)) continue;
            if (take(body[0], body + 1, size - 3)) return true;
            i += 3 + size;
        }
        return false;
    }
    Kind kind_;
};

// ---- Nothing and CMF ----------------------------------------------------------------------------------------
// 1E C0 -> triples [kind, value, 0]; kind 1 is the mode: 1 to 4 cancelling (high, mid, low, adaptive), 5 off, 7 transparency.
class Nothing : public Headphones {
public:
    bool Read(Link& link, State& state, int& strength) override {
        return Ask(link, Frame(0xC01E, {}), 1500, [&](const Bytes& b) {
            for (std::size_t i = 0; i + 10 <= b.size(); i++) {
                if (b[i] != 0x55 || (b[i + 3] | b[i + 4] << 8) != 0x401E) continue;
                const std::size_t n = b[i + 5];
                if (i + 10 + n > b.size() || NothingCrc(&b[i], 8 + n) != (b[i + 8 + n] | b[i + 9 + n] << 8)) continue;
                for (std::size_t at = i + 8; at + 3 <= i + 8 + n; at += 3) {
                    if (b[at] != 1) continue;
                    const Byte v = b[at + 1];
                    if (v >= 1 && v <= 4) strength = v;
                    state = { Off | Transparency | Cancelling, v >= 1 && v <= 4 ? Cancelling : v == 7 || v == 0xFE ? Transparency : v == 5 || v == 0 ? Off : None };
                    return state.mode != None;
                }
            }
            return false;
        });
    }
    Written Write(Link& link, unsigned mode, int strength) override {
        const Byte v = mode == Off ? 5 : mode == Transparency ? 7 : strength >= 1 && strength <= 4 ? (Byte)strength : 1;
        return link.Send(Frame(0xF00F, { 0x01, v, 0x00 })) ? Written::Asked : Written::No;
    }

private:
    static std::uint16_t NothingCrc(const Byte* data, std::size_t size) { return NothingEar::Crc16Modbus(data, size); }
    Bytes Frame(std::uint16_t cmd, const Bytes& payload) {
        Bytes f = { 0x55, 0x60, 0x01, (Byte)cmd, (Byte)(cmd >> 8), (Byte)payload.size(), 0x00, ++seq_ };
        f.insert(f.end(), payload.begin(), payload.end());
        const std::uint16_t crc = NothingCrc(f.data(), f.size());
        f.push_back((Byte)crc), f.push_back((Byte)(crc >> 8));
        return f;
    }
    Byte seq_ = 0;
};

// ---- Huawei and Honor ---------------------------------------------------------------------------------------
// 2B 2A -> field 1 = [level, mode], 0 off, 1 cancelling, 2 awareness; set with 2B 04, field 1 = [mode, FF], or 00 when off.
class Huawei : public Headphones {
public:
    bool Read(Link& link, State& state, int&) override {
        return Ask(link, Frame({ 0x2B, 0x2A, 0x01, 0x00, 0x02, 0x00 }), 1500, [&](const Bytes& b) {
            for (std::size_t i = 0; i + 8 <= b.size(); i++) {
                const std::size_t size = (std::size_t)(b[i + 1] << 8 | b[i + 2]) + 5;
                if (b[i] != 0x5A || size < 8 || i + size > b.size() || b[i + 4] != 0x2B || b[i + 5] != 0x2A) continue;
                if (huawei_freebuds::Crc(&b[i], size - 2) != (b[i + size - 2] << 8 | b[i + size - 1])) continue;
                for (std::size_t at = i + 6; at + 2 <= i + size - 2; at += 2 + b[at + 1]) {
                    if (b[at] != 1 || b[at + 1] != 2 || at + 4 > i + size - 2 || b[at + 3] > 2) continue;
                    state = { Off | Transparency | Cancelling, b[at + 3] == 0 ? Off : b[at + 3] == 1 ? Cancelling : Transparency };
                    return true;
                }
            }
            return false;
        });
    }
    Written Write(Link& link, unsigned mode, int) override {
        const Byte v = mode == Off ? 0 : mode == Cancelling ? 1 : 2;
        return link.Send(Frame({ 0x2B, 0x04, 0x01, 0x02, v, (Byte)(v ? 0xFF : 0x00) })) ? Written::Asked : Written::No;
    }

private:
    static Bytes Frame(const Bytes& body) {
        Bytes f = { 0x5A, 0x00, (Byte)(body.size() + 1), 0x00 };
        f.insert(f.end(), body.begin(), body.end());
        const std::uint16_t crc = huawei_freebuds::Crc(f.data(), f.size());
        f.push_back((Byte)(crc >> 8)), f.push_back((Byte)crc);
        return f;
    }
};

// ---- Soundcore ----------------------------------------------------------------------------------------------
// The state (01 01) carries, at a place that depends on the model, the block that 06 81 takes back: its first byte is the mode,
// 0 cancelling, 1 transparency, 2 normal.
class SoundcoreModes : public Headphones {
public:
    struct Place {
        const char* model;
        int at, size;
        bool twice;  // the third byte repeats the mode
    };
    static const Place* Find(const std::string& model) {
        static const Place places[] = {
            { "3004", 35, 4, false },  { "3027", 35, 4, false },  { "3028", 35, 4, false },  { "3029", 35, 4, false },  { "3030", 35, 4, false },
            { "3031", 36, 4, false },  { "3035", 70, 6, true },   { "3040", 49, 6, false },  { "3062", 69, 6, false },  { "3930", 77, 4, false },
            { "3931", 36, 4, false },  { "3935", 36, 4, false },  { "3933", 116, 4, false }, { "3939", 116, 4, false }, { "3936", 117, 6, false },
            { "3947", 126, 7, false }, { "3951", 77, 4, false },  { "3952", 121, 6, false }, { "3953", 121, 6, false }, { "3954", 125, 4, false },
            { "3955", 119, 7, false }, { "3957", 119, 7, false }, { "3959", 64, 7, true },   { "3968", 117, 6, false },
        };
        for (const Place& p : places)
            if (model == p.model) return &p;
        return nullptr;
    }
    bool Read(Link& link, State& state, int&) override {
        const auto ask = Soundcore::BuildEmptyRequest(Soundcore::kCmdState);
        Soundcore::Packet packet;
        if (!Ask(link, Bytes(ask.begin(), ask.end()), 2000, [&](const Bytes& b) { return Soundcore::FindInboundPacket(b.data(), b.size(), Soundcore::kCmdState, packet); })) return false;
        if (!place_) {
            std::string model = Soundcore::ExtractModelCode(packet.body);
            if (model.empty()) {  // the oldest ones do not give it with their state
                const auto serial = Soundcore::BuildEmptyRequest(Soundcore::kCmdSerialAndFw);
                Soundcore::Packet named;
                if (Ask(link, Bytes(serial.begin(), serial.end()), 1500, [&](const Bytes& b) { return Soundcore::FindInboundPacket(b.data(), b.size(), Soundcore::kCmdSerialAndFw, named); }))
                    model = Soundcore::ExtractModelCode(named.body);
            }
            place_ = Find(model);
        }
        if (!place_) return false;
        std::size_t at = (std::size_t)place_->at;
        // Liberty 4: a length says where what follows its buttons starts, 18 unless they change it.
        if (std::string(place_->model) == "3953" && packet.body.size() > 103 && packet.body[103] > 18) at += packet.body[103] - 18u;
        if (packet.body.size() < at + place_->size) return false;
        block_.assign(packet.body.begin() + at, packet.body.begin() + at + place_->size);
        if (block_[0] > 3) return false;  // not where it was expected: better not to touch anything
        state = { Off | Transparency | Cancelling, block_[0] == 0 ? Cancelling : block_[0] == 1 ? Transparency : block_[0] == 2 ? Off : None };
        return true;
    }
    Written Write(Link& link, unsigned mode, int) override {
        Bytes body = block_;
        body[0] = mode == Cancelling ? 0 : mode == Transparency ? 1 : 2;
        if (place_->twice) body[2] = body[0];
        const std::size_t whole = 10 + body.size();
        Bytes f = { 0x08, 0xEE, 0x00, 0x00, 0x00, 0x06, 0x81, (Byte)whole, (Byte)(whole >> 8) };
        f.insert(f.end(), body.begin(), body.end());
        f.push_back(Soundcore::Checksum(f.data(), f.size()));
        return link.Send(f) ? Written::Asked : Written::No;
    }

private:
    const Place* place_ = nullptr;
    Bytes block_;
};

// ---- Bose ---------------------------------------------------------------------------------------------------
// BMAP: [block] [function] [operator] [length] [payload]; operator 1 asks, 3 answers, 4 is an error.
//   1F 03  QC45, QuietComfort and Ultra: the profile in use, 0 quiet, 1 aware, and then those of the user. They have no off.
//   01 06  QC35: 0 off, 1 high, 2 wind, 3 low.
//   01 05  700: [steps, step, flags]; step 0 cancels the most and the last one lets everything through; flag 1 is on.
class Bose : public Headphones {
public:
    explicit Bose(bool steps) : steps_(steps) {}
    bool Read(Link& link, State& state, int& strength) override {
        if (!greeted_) {  // the QC35 say nothing until greeted
            Bytes hello;
            Get(link, 0x00, 0x01, hello);
            greeted_ = true;
        }
        Bytes p;
        if (way_ != 6 && way_ != 5 && !steps_ && Get(link, 0x1F, 0x03, p) && !p.empty()) {
            way_ = 0x1F;
            state = { Transparency | Cancelling, p[0] == 0 ? Cancelling : p[0] == 1 ? Transparency : None };
            return true;
        }
        if (way_ != 0x1F && way_ != 5 && !steps_ && Get(link, 0x01, 0x06, p) && !p.empty() && p[0] <= 3) {
            way_ = 6;
            if (p[0]) strength = p[0];
            state = { Off | Cancelling, p[0] ? Cancelling : Off };
            return true;
        }
        if (steps_ && Get(link, 0x01, 0x05, p) && p.size() >= 3 && p[0] >= 2 && p[1] < p[0]) {
            way_ = 5;
            last_ = p;
            const bool on = p[2] & 1, through = p[1] == p[0] - 1;
            if (on && !through) strength = p[1] + 1;
            state = { Transparency | Cancelling | (p[2] & 2 ? 0u : Off), !on ? Off : through ? Transparency : Cancelling };
            return true;
        }
        return false;
    }
    Written Write(Link& link, unsigned mode, int strength) override {
        Bytes f;
        if (way_ == 0x1F) f = { 0x1F, 0x03, 0x05, 0x02, (Byte)(mode == Transparency), 0x00 };
        else if (way_ == 6) f = { 0x01, 0x06, 0x02, 0x01, (Byte)(mode == Off ? 0 : strength >= 1 && strength <= 3 ? strength : 1) };
        else f = { 0x01, 0x05, 0x02, 0x02, mode == Transparency ? (Byte)(last_[0] - 1) : mode == Off ? last_[1] : (Byte)(strength >= 1 && strength < last_[0] ? strength - 1 : 0), (Byte)(mode != Off) };
        return link.Send(f) ? Written::Asked : Written::No;
    }

private:
    static bool Get(Link& link, Byte block, Byte function, Bytes& out) {
        bool ok = false;
        Ask(link, { block, function, 0x01, 0x00 }, 1200, [&](const Bytes& b) {
            for (std::size_t i = 0; i + 4 <= b.size() && i + 4 + b[i + 3] <= b.size(); i += 4 + b[i + 3]) {
                if (b[i] != block || b[i + 1] != function || ((b[i + 2] & 0x0F) != 3 && (b[i + 2] & 0x0F) != 4)) continue;
                ok = (b[i + 2] & 0x0F) == 3;
                out.assign(b.begin() + i + 4, b.begin() + i + 4 + b[i + 3]);
                return true;
            }
            return false;
        });
        return ok;
    }
    bool steps_, greeted_ = false;
    int way_ = 0;
    Bytes last_;
};

// ---- Those with a chip that speaks GAIA ---------------------------------------------------------------------
// FF [version] 00 [length] [vendor] [command] [payload]
inline Bytes Gaia(Byte version, std::uint16_t vendor, std::uint16_t command, const Bytes& payload) {
    Bytes f = { 0xFF, version, 0x00, (Byte)payload.size(), (Byte)(vendor >> 8), (Byte)vendor, (Byte)(command >> 8), (Byte)command };
    f.insert(f.end(), payload.begin(), payload.end());
    return f;
}
inline bool FindGaia(const Bytes& b, std::uint16_t vendor, std::uint16_t command, Bytes& payload) {
    for (std::size_t i = 0; i + 8 <= b.size(); i++) {
        if (b[i] != 0xFF || (b[i + 4] << 8 | b[i + 5]) != vendor || (b[i + 6] << 8 | b[i + 7]) != command || i + 8 + b[i + 3] > b.size()) continue;
        payload.assign(b.begin() + i + 8, b.begin() + i + 8 + b[i + 3]);
        return true;
    }
    return false;
}

// One command to ask and another to set, with a value for each mode: SoundPEATS, EarFun and Moondrop.
class GaiaModes : public Headphones {
public:
    struct Words {
        std::uint16_t vendor, get, reply, set;
        std::size_t at;               // of the mode in the reply
        Byte off, cancelling, transparency;           // as they are read
        Byte setOff, setCancelling, setTransparency;  // and as they are set
    };
    explicit GaiaModes(const Words& w) : w_(w) {}
    bool Read(Link& link, State& state, int&) override {
        Bytes p;
        if (!Ask(link, Gaia(4, w_.vendor, w_.get, {}), 1500, [&](const Bytes& b) { return FindGaia(b, w_.vendor, w_.reply, p); }) || p.size() <= w_.at) return false;
        const Byte v = p[w_.at];
        state = { Off | Transparency | Cancelling, v == w_.off ? Off : v == w_.cancelling ? Cancelling : v == w_.transparency ? Transparency : None };
        return true;
    }
    Written Write(Link& link, unsigned mode, int) override {
        return link.Send(Gaia(4, w_.vendor, w_.set, { mode == Off ? w_.setOff : mode == Cancelling ? w_.setCancelling : w_.setTransparency })) ? Written::Asked : Written::No;
    }

private:
    Words w_;
};
constexpr GaiaModes::Words kSoundPeats = { 0x000A, 0x0310, 0x8310, 0x0311, 1, 0, 1, 2, 0, 1, 2 };
constexpr GaiaModes::Words kEarFun = { 0x000A, 0x0315, 0x8315, 0x0314, 1, 0, 1, 2, 0, 1, 2 };
constexpr GaiaModes::Words kMoondrop = { 0x001D, 0x1003, 0x1103, 0x1004, 0, 0, 1, 2, 1, 2, 4 };

// Sennheiser MOMENTUM True Wireless 4: cancelling and transparency are two switches, and off is neither.
class SennheiserBuds : public Headphones {
public:
    bool Read(Link& link, State& state, int&) override {
        Bytes cancelling, through;
        if (!Get(link, 0x1A05, cancelling) || !Get(link, 0x1805, through)) return false;
        state = { Off | Transparency | Cancelling, through[0] ? Transparency : cancelling[0] ? Cancelling : Off };
        return true;
    }
    Written Write(Link& link, unsigned mode, int) override {
        bool ok = true;
        if (mode != Transparency) ok = Set(link, 0x1A04, mode == Cancelling);
        return ok && Set(link, 0x1804, mode == Transparency) ? Written::Asked : Written::No;
    }

private:
    static bool Get(Link& link, std::uint16_t command, Bytes& p) {
        return Ask(link, Gaia(3, 0x0495, command, {}), 1500, [&](const Bytes& b) { return FindGaia(b, 0x0495, command | 0x0100, p); }) && !p.empty();
    }
    static bool Set(Link& link, std::uint16_t command, bool on) {
        Bytes p;
        return Ask(link, Gaia(3, 0x0495, command, { (Byte)on }), 1500, [&](const Bytes& b) { return FindGaia(b, 0x0495, command | 0x0100, p); });
    }
};

// Sennheiser MOMENTUM 3: EB FE, version, type, 0, length, check, group, command and data, in pairs of bytes; ends in 2A.
// Group 17: 10 tells [1 cancelling | 2 transparency, kind], 11 switches transparency, 08 chooses the kind of cancelling. No off.
class SennheiserHeadset : public Headphones {
public:
    static Bytes Encode(int type, int command, const Bytes& data) {
        Bytes payload = { 0x17, 0x00, (Byte)command, (Byte)(command >> 8) };
        payload.insert(payload.end(), data.begin(), data.end());
        const Byte size = (Byte)payload.size();
        Bytes raw = { 0xEB, 0xFE, 1, 0, (Byte)type, 0, 0, 0, size, 0, Check(payload), 0 }, out;
        raw.insert(raw.end(), payload.begin(), payload.end());
        for (Byte b : raw) {
            if (b == 0x2A || b == 0x3F) out.push_back(0x3F);
            out.push_back(b == 0x2A ? 0x2F : b);
        }
        out.push_back(0x2A);
        return out;
    }
    bool Read(Link& link, State& state, int& strength) override {
        return Ask(link, Encode(1, 0x10, {}), 1500, [&](const Bytes& b) {
            Bytes raw;
            for (std::size_t i = 0; i < b.size(); i++) {
                if (b[i] == 0x3F && i + 1 < b.size()) raw.push_back(b[++i] == 0x2F ? 0x2A : b[i]);
                else if (b[i] != 0x2A) raw.push_back(b[i]);
                else {
                    const Bytes frame = std::move(raw);
                    raw.clear();
                    if (frame.size() < 17 || frame[0] != 0xEB || frame[1] != 0xFE || frame[8] != frame.size() - 12) continue;
                    if (frame[12] != 0x17 || frame[14] != 0x10 || Check(Bytes(frame.begin() + 12, frame.end())) != frame[10]) continue;
                    if (frame[16] != 1 && frame[16] != 2) continue;
                    if (frame[16] == 1 && frame.size() > 17) strength = frame[17];
                    state = { Transparency | Cancelling, frame[16] == 2 ? Transparency : Cancelling };
                    return true;
                }
            }
            return false;
        });
    }
    Written Write(Link& link, unsigned mode, int strength) override {
        const Bytes ask = mode == Transparency ? Encode(1, 0x11, {}) : Encode(1, 0x08, { (Byte)(strength == 3 || strength == 4 ? strength : 1) });
        return link.Send(ask) ? Written::Asked : Written::No;
    }

private:
    static Byte Check(const Bytes& data) {
        Byte crc = 0xFF;
        for (Byte b : data) {
            crc ^= b;
            for (int bit = 0; bit < 8; bit++) crc = (Byte)(crc & 0x80 ? crc << 1 ^ 0x07 : crc << 1);
        }
        return crc;
    }
};

// ---- Jabra Evolve2 55 ---------------------------------------------------------------------------------------
// 04 09 [seq] 47 13 BE 01 -> 09 04 [seq] [C6 + length] 13 BE ... [1 off | 4 cancelling]
class Jabra : public Headphones {
public:
    bool Read(Link& link, State& state, int&) override {
        return Ask(link, { 0x04, 0x09, ++seq_, 0x47, 0x13, 0xBE, 0x01 }, 1500, [&](const Bytes& b) {
            for (std::size_t i = 0; i + 7 <= b.size(); i++) {
                if (b[i] != 0x09 || b[i + 1] != 0x04 || b[i + 3] < 0xC7 || b[i + 4] != 0x13 || b[i + 5] != 0xBE) continue;
                const std::size_t n = b[i + 3] - 0xC6u;
                if (i + 6 + n > b.size()) continue;
                const Byte v = b[i + 5 + n];
                if (v != 1 && v != 4) continue;
                state = { Off | Cancelling, v == 1 ? Off : Cancelling };
                return true;
            }
            return false;
        });
    }
    Written Write(Link& link, unsigned mode, int) override {
        return link.Send({ 0x04, 0x09, ++seq_, 0x88, 0x13, 0xBE, 0x01, (Byte)(mode == Off ? 1 : 4) }) ? Written::Asked : Written::No;
    }

private:
    Byte seq_ = 0;
};

// ---- OPPO, realme and OnePlus -------------------------------------------------------------------------------
// AA [length] 00 00 [command, 2] [seq] [payload length, 2] [payload]; 010C 01 01 -> 810C ... [mode]; set with 0404 01 01 [mode].
class Oppo : public Headphones {
public:
    bool Read(Link& link, State& state, int& strength) override {
        return Ask(link, Frame(0x010C, { 0x01, 0x01 }), 1500, [&](const Bytes& b) {
            for (std::size_t i = 0; i + 10 <= b.size(); i++) {
                if (b[i] != 0xAA || b[i + 1] & 0x80 || (b[i + 4] | b[i + 5] << 8) != 0x810C) continue;
                const std::size_t n = b[i + 7] | b[i + 8] << 8;
                if (n < 3 || i + 9 + n > b.size() || b[i + 9] != 0) continue;
                const Byte v = b[i + 8 + n];
                const bool cancelling = v == 0x04 || v == 0x08 || v == 0x10 || v == 0x20;
                if (!cancelling && v != 0x01 && v != 0x02) continue;
                if (cancelling) strength = v;
                state = { Off | Transparency | Cancelling, cancelling ? Cancelling : v == 0x02 ? Transparency : Off };
                return true;
            }
            return false;
        });
    }
    Written Write(Link& link, unsigned mode, int strength) override {
        return link.Send(Frame(0x0404, { 0x01, 0x01, mode == Off ? (Byte)0x01 : mode == Transparency ? (Byte)0x02 : strength ? (Byte)strength : (Byte)0x08 })) ? Written::Asked : Written::No;
    }

private:
    Bytes Frame(std::uint16_t command, const Bytes& payload) {
        Bytes f = { 0xAA, (Byte)(7 + payload.size()), 0x00, 0x00, (Byte)command, (Byte)(command >> 8), ++seq_, (Byte)payload.size(), 0x00 };
        f.insert(f.end(), payload.begin(), payload.end());
        return f;
    }
    Byte seq_ = 0;
};

// ---- UGREEN HiTune Max5c ------------------------------------------------------------------------------------
// AA BB CC [command] [length] [data] [check] -> DD EE FF [command] [status] [length] [data]; the high half of the value keeps the
// strength and the low one is the mode: 0 off, 1 cancelling, 2 transparency.
class Ugreen : public Headphones {
public:
    bool Read(Link& link, State& state, int& strength) override {
        return Ask(link, Frame(4, 0), 1500, [&](const Bytes& b) {
            for (std::size_t i = 0; i + 10 <= b.size(); i++) {
                if (b[i] != 0xDD || b[i + 1] != 0xEE || b[i + 2] != 0xFF || b[i + 3] != 4 || b[i + 5] < 4) continue;
                const Byte v = b[i + 9];
                if ((v & 0x0F) > 2) continue;
                strength = v & 0xF0;
                state = { Off | Transparency | Cancelling, (v & 0x0F) == 0 ? Off : (v & 0x0F) == 1 ? Cancelling : Transparency };
                return true;
            }
            return false;
        });
    }
    Written Write(Link& link, unsigned mode, int strength) override {
        const int depth = strength >= 0xA0 ? strength & 0xF0 : 0xD0;  // adaptive, how it comes
        return link.Send(Frame(9, (Byte)(depth | (mode == Off ? 0 : mode == Cancelling ? 1 : 2)))) ? Written::Asked : Written::No;
    }

private:
    static Bytes Frame(Byte command, Byte value) {
        Bytes f = { 0xAA, 0xBB, 0xCC, command, 1, value };
        const std::uint16_t crc = NothingEar::Crc16Modbus(&f[3], 3);
        f.push_back((Byte)crc), f.push_back((Byte)(crc >> 8));
        return f;
    }
};

// ---- 1MORE SonoFlow -----------------------------------------------------------------------------------------
class OneMore : public Headphones {
public:
    bool Read(Link& link, State& state, int&) override {
        return Ask(link, { 0x11, 0x01, 0x00, 0x5F, 0x00, 0x00, 0x00, 0x0C, 0x43 }, 1500, [&](const Bytes& b) {
            for (std::size_t i = 0; i + 10 <= b.size(); i++) {
                if (b[i] != 0x01 || b[i + 1] != 0x01 || b[i + 2] != 0x00 || b[i + 3] != 0x5F) continue;
                const Byte v = b[i + 9];
                if (v != 0 && v != 1 && v != 3) continue;
                state = { Off | Transparency | Cancelling, v == 0 ? Off : v == 1 ? Cancelling : Transparency };
                return true;
            }
            return false;
        });
    }
    Written Write(Link& link, unsigned mode, int) override {
        return link.Send({ 0x11, 0x01, 0x00, 0x5E, 0x00, 0x01, 0x00, 0x13, 0x5C, (Byte)(mode == Off ? 0 : mode == Cancelling ? 1 : 3) }) ? Written::Asked : Written::No;
    }
};

// ---- Haylou S35 ANC -----------------------------------------------------------------------------------------
// They take the mode but never tell it.
class Haylou : public Headphones {
public:
    bool Read(Link&, State& state, int&) override {
        state = { Off | Transparency | Cancelling, None };
        return true;
    }
    Written Write(Link& link, unsigned mode, int) override {
        if (!link.Send({ 0xAA, 0xBB, 0xCC, 0xC0, 0x02, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x0F, 0xDD, 0xEE, 0xFF })) return Written::No;
        Bytes ignored;
        link.Receive(ignored, 500);
        const Byte v = mode == Off ? 0 : mode == Cancelling ? 1 : 2;
        return link.Send({ 0xAA, 0xBB, 0xCC, 0xC0, 0x08, 0x00, 0x04, 0x00, 0x02, 0x04, v, 0xDD, 0xEE, 0xFF }) ? Written::Confirmed : Written::No;
    }
};

// ---- which one ----------------------------------------------------------------------------------------------

enum class Service { Spp, SppOld, SonyOne, SonyTwo, Galaxy, Nothing, Soundcore, SennheiserBuds, SennheiserHeadset, Oppo, Gaia };

struct Family {
    std::vector<Service> services;  // where they listen, to try in order; empty: not one of these
    std::unique_ptr<Headphones> (*make)(const std::wstring& name) = nullptr;
};

inline std::wstring Lower(std::wstring name) {
    for (auto& ch : name) ch = (wchar_t)std::towlower(ch);
    return name;
}

// By the name they announce. Being here only means they are asked: without a proper answer, no control is offered.
inline Family FamilyOf(const std::wstring& given) {
    const std::wstring name = Lower(given);
    auto has = [&](std::initializer_list<const wchar_t*> words) { return std::any_of(words.begin(), words.end(), [&](const wchar_t* w) { return name.find(w) != std::wstring::npos; }); };
    using Make = std::unique_ptr<Headphones>;
    if (has({ L"galaxy buds" })) {
        if (has({ L"buds on" })) return {};
        return { has({ L"buds+", L"buds plus", L"buds pro", L"buds live", L"buds2", L"buds3", L"buds4", L"buds fe", L"buds core", L"buds 2", L"buds 3", L"buds 4" }) ? std::vector<Service>{ Service::Galaxy, Service::Spp } : std::vector<Service>{ Service::SppOld },
                 [](const std::wstring& n) -> Make {
                     auto in = [&](const wchar_t* w) { return n.find(w) != std::wstring::npos; };
                     using K = Galaxy::Kind;
                     return std::make_unique<Galaxy>(in(L"buds live") ? K::Live : in(L"buds+") || in(L"buds plus") ? K::Ambient : in(L"buds4") || in(L"buds 4") ? K::Adaptive
                                                     : in(L"buds pro") || in(L"buds2") || in(L"buds3") || in(L"buds 2") || in(L"buds 3") || in(L"buds fe") || in(L"buds core") ? K::Modes : K::First);
                 } };
    }
    if (has({ L"wh-", L"wf-", L"wi-", L"linkbuds", L"ult wear" })) return { { Service::SonyOne, Service::SonyTwo }, [](const std::wstring&) -> Make { return std::make_unique<Sony>(); } };
    if (has({ L"bose" }) && (!has({ L"soundlink", L"soundbar", L"revolve", L"soundwear" }) || has({ L"around" })))
        return { { Service::Spp }, [](const std::wstring& n) -> Make { return std::make_unique<Bose>(n.find(L"700") != std::wstring::npos); } };
    if (has({ L"ugreen" }) && has({ L"max5c", L"max 5c" })) return { { Service::Spp }, [](const std::wstring&) -> Make { return std::make_unique<Ugreen>(); } };
    if (has({ L"soundpeats" })) return { { Service::Spp }, [](const std::wstring&) -> Make { return std::make_unique<GaiaModes>(kSoundPeats); } };
    if (has({ L"earfun" })) return { { Service::Spp }, [](const std::wstring&) -> Make { return std::make_unique<GaiaModes>(kEarFun); } };
    if (has({ L"space travel 2" })) return { { Service::Spp, Service::Gaia }, [](const std::wstring&) -> Make { return std::make_unique<GaiaModes>(kMoondrop); } };
    if (has({ L"1more sonoflow" })) return { { Service::Spp, Service::Gaia }, [](const std::wstring&) -> Make { return std::make_unique<OneMore>(); } };
    if (has({ L"s35 anc" })) return { { Service::Spp }, [](const std::wstring&) -> Make { return std::make_unique<Haylou>(); } };
    if (has({ L"momentum true wireless 4", L"momentum tw 4", L"mtw4" })) return { { Service::SennheiserBuds }, [](const std::wstring&) -> Make { return std::make_unique<SennheiserBuds>(); } };
    if (has({ L"momentum 3" })) return { { Service::SennheiserHeadset }, [](const std::wstring&) -> Make { return std::make_unique<SennheiserHeadset>(); } };
    if (has({ L"evolve2 55" })) return { { Service::Spp }, [](const std::wstring&) -> Make { return std::make_unique<Jabra>(); } };
    if (has({ L"freebuds", L"freelace pro", L"honor earbuds" })) return { { Service::Spp }, [](const std::wstring&) -> Make { return std::make_unique<Huawei>(); } };
    if (has({ L"oppo enco", L"realme buds", L"oneplus buds" })) return { { Service::Spp, Service::Oppo }, [](const std::wstring&) -> Make { return std::make_unique<Oppo>(); } };
    if (has({ L"soundcore", L"anker life", L"life q", L"life tune", L"life p3", L"life a2", L"life dot", L"life note", L"space q45", L"space one", L"space a40", L"liberty ", L"sport x20" }))
        return { { Service::Soundcore, Service::Spp }, [](const std::wstring&) -> Make { return std::make_unique<SoundcoreModes>(); } };
    if (NothingEar::LooksLikeNothingAudio(name)) return { { Service::Nothing }, [](const std::wstring&) -> Make { return std::make_unique<Nothing>(); } };
    return {};
}

enum class Outcome { Failed, Done, Reconnect };  // Reconnect: it was sent; to know the result, it has to be read over a new link

// Reads the mode and, if `want` is another one of those it has, asks for it and checks that it was taken.
// Afterwards `state` is what the headphones say, which may not be what was asked.
inline Outcome Talk(Headphones& headphones, Link& link, unsigned want, State& state, int& strength) {
    if (!headphones.Read(link, state, strength)) return Outcome::Failed;
    if (!want || want == state.mode) return Outcome::Done;
    if (!(want & state.modes)) return Outcome::Failed;
    switch (headphones.Write(link, want, strength)) {
        case Headphones::Written::No: return Outcome::Failed;
        case Headphones::Written::Reconnect: return Outcome::Reconnect;
        case Headphones::Written::Confirmed: state.mode = want; return Outcome::Done;
        case Headphones::Written::Asked: break;
    }
    // Some still give the previous mode for a moment.
    int kept = strength;
    for (int n = 0; n < 4; n++) {
        Bytes ignored;
        link.Receive(ignored, 200);
        State now;
        if (!headphones.Read(link, now, kept)) continue;
        state = now;
        if (now.mode == want) break;
    }
    strength = kept;
    return Outcome::Done;
}

}  // namespace noise
