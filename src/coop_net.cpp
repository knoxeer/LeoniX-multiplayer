// project: TheVild
#include <winsock2.h>
#include <ws2tcpip.h>
#include "coop_net.h"
#include <cstdio>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "bcrypt.lib")

namespace tv::coop {
namespace {

const char MAGIC[4] = {'L', 'X', 'C', '1'};
enum Packet : uint8_t { P_CREATE = 1, P_JOIN = 2, P_DATA = 3, P_PING = 4, P_LEAVE = 5,
                        P_WHERE = 0x0D, P_NEAR = 0x0E, P_CLAIM = 0x0F, P_REPORT = 0x10,
                        P_WELCOME = 0x81, P_ERROR = 0x82, P_ROSTER = 0x83, P_PONG = 0x84, P_OWNER = 0x8F, P_TUNE = 0x90 };
constexpr ULONG ITERATIONS = 20000;
constexpr size_t TAG = 16, BLOB_HEAD = 12, QUEUE_MAX = 256;

template <class T> void put(std::string& out, T value) { out.append(reinterpret_cast<const char*>(&value), sizeof value); }
template <class T> bool take(const std::string& in, size_t& at, T* value)
{
    if (at + sizeof(T) > in.size()) return false;
    std::memcpy(value, in.data() + at, sizeof(T));
    at += sizeof(T);
    return true;
}
bool finite(const float* values, size_t count, float limit)
{
    for (size_t i = 0; i < count; ++i) if (!std::isfinite(values[i]) || std::fabs(values[i]) > limit) return false;
    return true;
}
std::string header(uint8_t kind, uint32_t session)
{
    std::string out(MAGIC, 4);
    put(out, kind);
    put(out, session);
    return out;
}
bool random_bytes(void* out, ULONG size)
{
    return BCRYPT_SUCCESS(BCryptGenRandom(nullptr, static_cast<PUCHAR>(out), size, BCRYPT_USE_SYSTEM_PREFERRED_RNG));
}

}  // namespace

bool derive_key(const std::string& password, uint32_t session, uint8_t key[32], uint8_t verifier[32])
{
    if (password.empty()) return false;
    BCRYPT_ALG_HANDLE hmac = nullptr, sha = nullptr;
    bool ok = BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&hmac, BCRYPT_SHA256_ALGORITHM, nullptr, BCRYPT_ALG_HANDLE_HMAC_FLAG)) &&
              BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&sha, BCRYPT_SHA256_ALGORITHM, nullptr, 0));
    const std::string salt = "LeoniX coop v1 " + std::to_string(session);
    ok = ok && BCRYPT_SUCCESS(BCryptDeriveKeyPBKDF2(hmac, reinterpret_cast<PUCHAR>(const_cast<char*>(password.data())),
        static_cast<ULONG>(password.size()), reinterpret_cast<PUCHAR>(const_cast<char*>(salt.data())),
        static_cast<ULONG>(salt.size()), ITERATIONS, key, 32, 0));
    BCRYPT_HASH_HANDLE hash = nullptr;
    static const char label[] = "LeoniX coop verifier";
    ok = ok && BCRYPT_SUCCESS(BCryptCreateHash(sha, &hash, nullptr, 0, nullptr, 0, 0)) &&
         BCRYPT_SUCCESS(BCryptHashData(hash, key, 32, 0)) &&
         BCRYPT_SUCCESS(BCryptHashData(hash, reinterpret_cast<PUCHAR>(const_cast<char*>(label)), sizeof label - 1, 0)) &&
         BCRYPT_SUCCESS(BCryptFinishHash(hash, verifier, 32, 0));
    if (hash) BCryptDestroyHash(hash);
    if (sha) BCryptCloseAlgorithmProvider(sha, 0);
    if (hmac) BCryptCloseAlgorithmProvider(hmac, 0);
    return ok;
}

Cipher::~Cipher()
{
    if (key_) BCryptDestroyKey(key_);
    if (algorithm_) BCryptCloseAlgorithmProvider(algorithm_, 0);
}
bool Cipher::init(const uint8_t key[32])
{
    if (key_ || algorithm_) return false;
    static const wchar_t gcm[] = BCRYPT_CHAIN_MODE_GCM;
    return BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&algorithm_, BCRYPT_AES_ALGORITHM, nullptr, 0)) &&
           BCRYPT_SUCCESS(BCryptSetProperty(algorithm_, BCRYPT_CHAINING_MODE, reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(gcm)), sizeof gcm, 0)) &&
           BCRYPT_SUCCESS(BCryptGenerateSymmetricKey(algorithm_, &key_, nullptr, 0, const_cast<PUCHAR>(key), 32, 0));
}
bool Cipher::seal(const std::string& aad, uint32_t epoch, uint64_t counter, const std::string& plain, std::string* blob) const
{
    if (!key_ || plain.size() > 1200) return false;
    uint8_t nonce[12], tag[TAG];
    std::memcpy(nonce, &epoch, 4);
    std::memcpy(nonce + 4, &counter, 8);
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
    BCRYPT_INIT_AUTH_MODE_INFO(info);
    info.pbNonce = nonce;
    info.cbNonce = sizeof nonce;
    info.pbAuthData = reinterpret_cast<PUCHAR>(const_cast<char*>(aad.data()));
    info.cbAuthData = static_cast<ULONG>(aad.size());
    info.pbTag = tag;
    info.cbTag = TAG;
    std::string cipher(plain.size(), '\0');
    ULONG written = 0;
    if (!BCRYPT_SUCCESS(BCryptEncrypt(key_, reinterpret_cast<PUCHAR>(const_cast<char*>(plain.data())), static_cast<ULONG>(plain.size()),
            &info, nullptr, 0, reinterpret_cast<PUCHAR>(cipher.data()), static_cast<ULONG>(cipher.size()), &written, 0)) ||
        written != plain.size()) return false;
    blob->assign(reinterpret_cast<const char*>(nonce), sizeof nonce);
    *blob += cipher;
    blob->append(reinterpret_cast<const char*>(tag), TAG);
    return true;
}
bool Cipher::open(const std::string& aad, const std::string& blob, uint32_t* epoch, uint64_t* counter, std::string* plain) const
{
    if (!key_ || blob.size() < BLOB_HEAD + TAG) return false;
    uint8_t nonce[12], tag[TAG];
    std::memcpy(nonce, blob.data(), sizeof nonce);
    std::memcpy(tag, blob.data() + blob.size() - TAG, TAG);
    const size_t size = blob.size() - BLOB_HEAD - TAG;
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
    BCRYPT_INIT_AUTH_MODE_INFO(info);
    info.pbNonce = nonce;
    info.cbNonce = sizeof nonce;
    info.pbAuthData = reinterpret_cast<PUCHAR>(const_cast<char*>(aad.data()));
    info.cbAuthData = static_cast<ULONG>(aad.size());
    info.pbTag = tag;
    info.cbTag = TAG;
    std::string out(size, '\0');
    ULONG written = 0;
    if (!BCRYPT_SUCCESS(BCryptDecrypt(key_, reinterpret_cast<PUCHAR>(const_cast<char*>(blob.data() + BLOB_HEAD)), static_cast<ULONG>(size),
            &info, nullptr, 0, reinterpret_cast<PUCHAR>(out.data()), static_cast<ULONG>(out.size()), &written, 0)) ||
        written != size) return false;
    std::memcpy(epoch, nonce, 4);
    std::memcpy(counter, nonce + 4, 8);
    *plain = std::move(out);
    return true;
}

std::string clean_text(const std::string& text, size_t limit)
{
    std::string out;
    for (size_t i = 0; i < text.size();) {
        const auto c = static_cast<unsigned char>(text[i]);
        size_t length = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
        bool valid = length && i + length <= text.size();
        for (size_t k = 1; valid && k < length; ++k) valid = (static_cast<unsigned char>(text[i + k]) & 0xC0) == 0x80;
        if (!valid) { ++i; continue; }
        if (length == 1 && (c < 0x20 || c == 0x7F)) { ++i; continue; }
        if (out.size() + length > limit) break;
        out.append(text, i, length);
        i += length;
    }
    const auto first = out.find_first_not_of(' '), last = out.find_last_not_of(' ');
    return first == std::string::npos ? std::string() : out.substr(first, last - first + 1);
}

bool parse_server(const std::string& text, std::string* host, uint16_t* port)
{
    const auto trimmed = clean_text(text, 253);
    if (trimmed.empty() || trimmed.find(' ') != std::string::npos) return false;
    const auto colon = trimmed.rfind(':');
    *host = trimmed.substr(0, colon);
    *port = DEFAULT_PORT;
    if (colon != std::string::npos) {
        const auto digits = trimmed.substr(colon + 1);
        if (digits.empty() || digits.size() > 5 || digits.find_first_not_of("0123456789") != std::string::npos) return false;
        const int value = std::stoi(digits);
        if (value < 1 || value > 65535) return false;
        *port = static_cast<uint16_t>(value);
    }
    return !host->empty() && host->find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-") == std::string::npos;
}

std::string encode_state(const PlayerState& s)
{
    std::string out;
    put(out, static_cast<uint8_t>(KIND_STATE));
    put(out, s.flags);
    put(out, s.ped_model);
    for (float v : s.pos) put(out, v);
    put(out, s.heading);
    put(out, s.speed);
    put(out, s.car_model);
    for (float v : s.car_pos) put(out, v);
    for (float v : s.car_rot) put(out, v);
    for (float v : s.car_vel) put(out, v);
    put(out, s.seat);
    const auto nick = clean_text(s.nick, NICK_MAX);
    put(out, static_cast<uint8_t>(nick.size()));
    out += nick;
    put(out, s.sent_ms);
    put(out, s.car_id);
    put(out, s.car_epoch);
    return out;
}
namespace {
constexpr uint8_t COMPACT_KEY = 0x80;
constexpr int32_t I24_MAX = (1 << 23) - 1;
void put_i24(std::string& out, float metres)
{
    const int32_t cm = static_cast<int32_t>(std::lround(std::clamp(metres * 100.f, -static_cast<float>(I24_MAX), static_cast<float>(I24_MAX))));
    const uint32_t raw = static_cast<uint32_t>(cm) & 0xFFFFFF;
    out.push_back(static_cast<char>(raw & 0xFF));
    out.push_back(static_cast<char>((raw >> 8) & 0xFF));
    out.push_back(static_cast<char>((raw >> 16) & 0xFF));
}
bool take_i24(const std::string& in, size_t& at, float* metres)
{
    if (at + 3 > in.size()) return false;
    uint32_t raw = static_cast<uint8_t>(in[at]) | static_cast<uint8_t>(in[at + 1]) << 8 | static_cast<uint32_t>(static_cast<uint8_t>(in[at + 2])) << 16;
    at += 3;
    if (raw & 0x800000) raw |= 0xFF000000u;  // знак 24-битного числа
    *metres = static_cast<float>(static_cast<int32_t>(raw)) / 100.f;
    return true;
}
// Угол в 16 бит: [-180, 180) → 0..65535, шаг 0.0055°.
uint16_t pack_angle(float degrees)
{
    float d = std::fmod(degrees, 360.f);
    if (d < 0) d += 360.f;
    return static_cast<uint16_t>(static_cast<uint32_t>(std::lround(d / 360.f * 65536.f)) & 0xFFFF);
}
float unpack_angle(uint16_t raw)
{
    const float d = raw / 65536.f * 360.f;
    return d >= 180.f ? d - 360.f : d;
}
int16_t pack_speed(float metres) { return static_cast<int16_t>(std::lround(std::clamp(metres * 100.f, -32767.f, 32767.f))); }
}  // namespace

std::string encode_compact(const PlayerState& s, bool key)
{
    std::string out;
    const bool car = s.flags & FLAG_VEHICLE;
    put(out, static_cast<uint8_t>(KIND_COMPACT));
    put(out, static_cast<uint8_t>((s.flags & 0x7F) | (key ? COMPACT_KEY : 0)));
    put(out, s.sent_ms);
    if (key) {
        put(out, s.ped_model);
        const auto nick = clean_text(s.nick, NICK_MAX);
        put(out, static_cast<uint8_t>(nick.size()));
        out += nick;
        if (car) put(out, s.car_model);
    }
    if (!car) {
        for (float v : s.pos) put_i24(out, v);
        put(out, pack_angle(s.heading));
        put(out, static_cast<uint16_t>(std::lround(std::clamp(s.speed, 0.f, 300.f) * 100.f)));
        return out;
    }
    for (float v : s.car_pos) put_i24(out, v);
    for (float v : s.car_rot) put(out, pack_angle(v));
    for (float v : s.car_vel) put(out, pack_speed(v));
    put(out, s.seat);
    if (s.flags & FLAG_DRIVER) {
        put(out, s.car_id);
        put(out, s.car_epoch);
    }
    return out;
}

bool needs_key(const PlayerState& now, const PlayerState& sent)
{
    return now.ped_model != sent.ped_model || now.car_model != sent.car_model || now.nick != sent.nick ||
           ((now.flags ^ sent.flags) & FLAG_VEHICLE);
}
bool state_changed(const PlayerState& now, const PlayerState& sent)
{
    if (now.flags != sent.flags || needs_key(now, sent) || now.seat != sent.seat || now.car_id != sent.car_id ||
        now.car_epoch != sent.car_epoch) return true;
    auto moved = [](const float* a, const float* b) {
        return std::fabs(a[0] - b[0]) > 0.02f || std::fabs(a[1] - b[1]) > 0.02f || std::fabs(a[2] - b[2]) > 0.02f;
    };
    auto turned = [](float a, float b) {
        float d = std::fmod(std::fabs(a - b), 360.f);
        return std::min(d, 360.f - d) > 1.f;
    };
    if (now.flags & FLAG_VEHICLE)
        return moved(now.car_pos, sent.car_pos) || turned(now.car_rot[0], sent.car_rot[0]) || turned(now.car_rot[1], sent.car_rot[1]) ||
               turned(now.car_rot[2], sent.car_rot[2]);
    return moved(now.pos, sent.pos) || turned(now.heading, sent.heading) || std::fabs(now.speed - sent.speed) > 0.1f;
}
bool send_due(double now, double last, double interval, double frame)
{
    return now - last >= interval - std::clamp(frame, 0.0, 0.1) * 0.5;
}

double send_mark(double now, double last, double interval)
{
    return last < 0 || now - last > 1.5 * interval ? now : last + interval;
}

double send_interval(float nearest, bool changed)
{
    if (!changed) return 0.5;
    if (nearest < 150) return 1.0 / tuned(TUNE_NEAR_RATE);  // рядом — до 30 кадров в секунду (не больше FPS: один кадр игры — одно состояние)
    if (nearest < 500) return 0.2;
    return 0.5;
}

namespace {
bool decode_compact(const std::string& data, PlayerState* s, const PlayerState* previous)
{
    size_t at = 0;
    uint8_t kind = 0, flags = 0;
    PlayerState r;
    if (!take(data, at, &kind) || kind != KIND_COMPACT || !take(data, at, &flags) || !take(data, at, &r.sent_ms)) return false;
    r.timed = true;
    const bool key = flags & COMPACT_KEY;
    r.flags = flags & 0x7F;
    const bool car = r.flags & FLAG_VEHICLE;
    if (key) {
        uint8_t nick = 0;
        if (!take(data, at, &r.ped_model) || !take(data, at, &nick) || nick > NICK_MAX || at + nick > data.size()) return false;
        r.nick = clean_text(data.substr(at, nick), NICK_MAX);
        at += nick;
        if (car && !take(data, at, &r.car_model)) return false;
    } else {
        if (!previous) return false;
        r.ped_model = previous->ped_model;
        r.nick = previous->nick;
        r.car_model = previous->car_model;
        if (car && !r.car_model) return false;  // сел в машину, а её модели мы ещё не знаем: ждём ключевой кадр
    }
    if (!car) {
        uint16_t heading = 0, speed = 0;
        bool ok = true;
        for (float& v : r.pos) ok = ok && take_i24(data, at, &v);
        if (!ok || !take(data, at, &heading) || !take(data, at, &speed)) return false;
        r.heading = unpack_angle(heading);
        r.speed = speed / 100.f;
        r.car_model = 0;
    } else {
        bool ok = true;
        for (float& v : r.car_pos) ok = ok && take_i24(data, at, &v);
        for (float& v : r.car_rot) {
            uint16_t raw = 0;
            ok = ok && take(data, at, &raw);
            v = unpack_angle(raw);
        }
        for (float& v : r.car_vel) {
            int16_t raw = 0;
            ok = ok && take(data, at, &raw);
            v = raw / 100.f;
        }
        if (!ok || !take(data, at, &r.seat)) return false;
        if ((r.flags & FLAG_DRIVER) && !(take(data, at, &r.car_id) && take(data, at, &r.car_epoch))) return false;
        for (int i = 0; i < 3; ++i) r.pos[i] = r.car_pos[i];
        r.heading = r.car_rot[2];
        r.speed = std::sqrt(r.car_vel[0] * r.car_vel[0] + r.car_vel[1] * r.car_vel[1] + r.car_vel[2] * r.car_vel[2]);
    }
    if (at != data.size() || r.seat < -1 || r.seat > 16 || !finite(r.pos, 3, 20000) || !finite(r.car_pos, 3, 20000)) return false;
    if ((r.flags & FLAG_READY) && !r.ped_model) return false;
    *s = std::move(r);
    return true;
}
}  // namespace

bool decode_state(const std::string& data, PlayerState* s, const PlayerState* previous)
{
    if (!data.empty() && static_cast<uint8_t>(data[0]) == KIND_COMPACT) return decode_compact(data, s, previous);
    size_t at = 0;
    uint8_t kind = 0, nick = 0;
    PlayerState r;
    bool ok = take(data, at, &kind) && kind == KIND_STATE && take(data, at, &r.flags) && take(data, at, &r.ped_model);
    for (float& v : r.pos) ok = ok && take(data, at, &v);
    ok = ok && take(data, at, &r.heading) && take(data, at, &r.speed) && take(data, at, &r.car_model);
    for (float& v : r.car_pos) ok = ok && take(data, at, &v);
    for (float& v : r.car_rot) ok = ok && take(data, at, &v);
    for (float& v : r.car_vel) ok = ok && take(data, at, &v);
    ok = ok && take(data, at, &r.seat) && take(data, at, &nick) && nick <= NICK_MAX && at + nick <= data.size();
    if (!ok) return false;
    r.nick = clean_text(data.substr(at, nick), NICK_MAX);
    at += nick;
    // Время отправки добавлено позже: пакет без него — от старой версии мода.
    if (at != data.size()) {
        if (!take(data, at, &r.sent_ms)) return false;
        r.timed = true;
        // Владение машиной — ещё позже; без него пакет тоже принимаем.
        if (at != data.size() && !(take(data, at, &r.car_id) && take(data, at, &r.car_epoch))) return false;
        if (at != data.size()) return false;
    }
    if (!(r.flags & FLAG_DRIVER)) r.car_id = 0, r.car_epoch = 0;
    // Координаты карты в пределах ±20 км, скорости до 300 м/с, углы до ±720°.
    if (!finite(r.pos, 3, 20000) || !finite(&r.heading, 1, 720) || !finite(&r.speed, 1, 300) ||
        !finite(r.car_pos, 3, 20000) || !finite(r.car_rot, 3, 720) || !finite(r.car_vel, 3, 300) || r.seat < -1 || r.seat > 16)
        return false;
    if (!(r.flags & FLAG_VEHICLE)) r.car_model = 0;
    if ((r.flags & FLAG_READY) && !r.ped_model) return false;
    *s = std::move(r);
    return true;
}
std::string encode_body(const BodyState& b)
{
    std::string out;
    put(out, static_cast<uint8_t>(KIND_BODY));
    put(out, b.flags);
    put(out, b.weapon);
    for (float v : b.aim) put(out, v);
    put(out, b.health);
    put(out, b.wanted);
    put(out, b.shots);
    return out;
}
bool decode_body(const std::string& data, BodyState* b)
{
    size_t at = 0;
    uint8_t kind = 0;
    BodyState r;
    bool ok = take(data, at, &kind) && kind == KIND_BODY && take(data, at, &r.flags) && take(data, at, &r.weapon);
    for (float& v : r.aim) ok = ok && take(data, at, &v);
    ok = ok && take(data, at, &r.health) && take(data, at, &r.wanted) && take(data, at, &r.shots) && at == data.size();
    if (!ok || !finite(r.aim, 3, 20000) || r.health > 100 || r.wanted > 6 || r.flags >= 128) return false;
    *b = r;
    return true;
}
std::string encode_look(const LookState& look)
{
    std::string out;
    put(out, static_cast<uint8_t>(KIND_LOOK));
    put(out, look.revision);
    const size_t count = std::min(look.items.size(), LOOK_MAX);
    put(out, static_cast<uint8_t>(count));
    for (size_t i = 0; i < count; ++i) put(out, look.items[i]);
    return out;
}
bool decode_look(const std::string& data, LookState* look)
{
    size_t at = 0;
    uint8_t kind = 0, count = 0;
    LookState r;
    if (!take(data, at, &kind) || kind != KIND_LOOK || !take(data, at, &r.revision) || !take(data, at, &count) || count > LOOK_MAX ||
        at + count * sizeof(uint32_t) != data.size()) return false;
    for (uint8_t i = 0; i < count; ++i) {
        uint32_t key = 0;
        take(data, at, &key);
        if (!key) return false;
        r.items.push_back(key);
    }
    *look = std::move(r);
    return true;
}
std::string encode_ping(int rtt)
{
    std::string out;
    put(out, static_cast<uint8_t>(KIND_PING));
    put(out, static_cast<uint16_t>(std::clamp(rtt, 0, 9999)));
    return out;
}
bool decode_ping(const std::string& data, int* rtt)
{
    size_t at = 0;
    uint8_t kind = 0;
    uint16_t value = 0;
    if (!take(data, at, &kind) || kind != KIND_PING || !take(data, at, &value) || at != data.size() || value > 9999) return false;
    *rtt = value;
    return true;
}
std::string encode_event(uint32_t stream, uint32_t first, const Event& e)
{
    std::string out;
    put(out, static_cast<uint8_t>(KIND_EVENT));
    put(out, stream);
    put(out, first);
    put(out, e.seq);
    put(out, e.type);
    put(out, static_cast<uint8_t>(std::min(e.payload.size(), EVENT_PAYLOAD_MAX)));
    return out + e.payload.substr(0, EVENT_PAYLOAD_MAX);
}
bool decode_event(const std::string& data, uint32_t* stream, uint32_t* first, Event* e)
{
    size_t at = 0;
    uint8_t kind = 0, size = 0;
    Event r;
    if (!take(data, at, &kind) || kind != KIND_EVENT || !take(data, at, stream) || !take(data, at, first) || !take(data, at, &r.seq) || !r.seq ||
        !take(data, at, &r.type) || !take(data, at, &size) || size > EVENT_PAYLOAD_MAX || at + size != data.size()) return false;
    r.payload = data.substr(at);
    *e = std::move(r);
    return true;
}
std::string encode_ack(int to, uint32_t stream, const std::vector<uint32_t>& seqs)
{
    std::string out;
    put(out, static_cast<uint8_t>(KIND_ACK));
    put(out, static_cast<uint8_t>(to));
    put(out, stream);
    const size_t count = std::min<size_t>(seqs.size(), 64);
    put(out, static_cast<uint8_t>(count));
    for (size_t i = 0; i < count; ++i) put(out, seqs[i]);
    return out;
}
bool decode_ack(const std::string& data, int* to, uint32_t* stream, std::vector<uint32_t>* seqs)
{
    size_t at = 0;
    uint8_t kind = 0, target = 0, count = 0;
    if (!take(data, at, &kind) || kind != KIND_ACK || !take(data, at, &target) || !take(data, at, stream) || !take(data, at, &count) ||
        count > 64 || at + count * 4u != data.size()) return false;
    *to = target;
    seqs->assign(count, 0);
    for (auto& seq : *seqs) take(data, at, &seq);
    return true;
}
std::string event_place(const float pos[3])
{
    std::string out;
    for (int i = 0; i < 3; ++i) put_i24(out, pos[i]);
    return out;
}
bool read_place(const std::string& payload, float pos[3])
{
    size_t at = 0;
    for (int i = 0; i < 3; ++i) if (!take_i24(payload, at, &pos[i])) return false;
    return at == payload.size();
}
std::string event_car(uint32_t car_id, int8_t seat)
{
    std::string out;
    put(out, car_id);
    put(out, seat);
    return out;
}
std::string event_hit(int target, int amount, uint32_t weapon)
{
    std::string out;
    put(out, static_cast<uint8_t>(std::clamp(target, 0, 255)));
    put(out, static_cast<uint16_t>(std::clamp(amount, 0, HIT_MAX)));
    put(out, weapon);
    return out;
}
std::string event_kill(int killer, uint32_t weapon)
{
    std::string out;
    put(out, static_cast<uint8_t>(std::clamp(killer, 0, 255)));
    put(out, weapon);
    return out;
}
bool read_kill(const std::string& payload, int* killer, uint32_t* weapon)
{
    size_t at = 0;
    uint8_t who = 0;
    if (!take(payload, at, &who) || !take(payload, at, weapon) || at != payload.size()) return false;
    *killer = who;
    return true;
}
bool read_hit(const std::string& payload, int* target, int* amount, uint32_t* weapon)
{
    size_t at = 0;
    uint8_t who = 0;
    uint16_t much = 0;
    if (!take(payload, at, &who) || !take(payload, at, &much) || !take(payload, at, weapon) || at != payload.size()) return false;
    *target = who;
    *amount = much;
    return who > 0 && much > 0 && much <= HIT_MAX;
}
bool read_car(const std::string& payload, uint32_t* car_id, int8_t* seat)
{
    size_t at = 0;
    return take(payload, at, car_id) && take(payload, at, seat) && at == payload.size() && *seat >= -1 && *seat <= 16;
}

bool EventOut::post(uint8_t type, const std::string& payload, const std::vector<int>& waiters, double now)
{
    if (queue_.size() >= QUEUE) {
        ++refused;
        return false;
    }
    Pending item;
    item.event = {++seq_, type, payload.substr(0, EVENT_PAYLOAD_MAX)};
    item.waiters = waiters;
    item.posted = item.next = now;
    queue_.push_back(std::move(item));
    return true;
}
void EventOut::ack(int from, uint32_t stream, uint32_t seq)
{
    if (stream != stream_) return;
    for (auto& item : queue_)
        if (item.event.seq == seq) item.waiters.erase(std::remove(item.waiters.begin(), item.waiters.end(), from), item.waiters.end());
    queue_.erase(std::remove_if(queue_.begin(), queue_.end(), [](const Pending& p) { return p.sent && p.waiters.empty(); }), queue_.end());
}
void EventOut::left(int member)
{
    for (auto& item : queue_) item.waiters.erase(std::remove(item.waiters.begin(), item.waiters.end(), member), item.waiters.end());
    queue_.erase(std::remove_if(queue_.begin(), queue_.end(), [](const Pending& p) { return p.sent && p.waiters.empty(); }), queue_.end());
}
std::vector<std::string> EventOut::due(double now, int rtt_ms)
{
    std::vector<std::string> out;
    const double base = std::max(0.25, 1.5 * std::max(rtt_ms, 0) / 1000.0);
    for (auto& item : queue_) {
        if (now - item.posted > EXPIRE) continue;
        if (item.sent && (item.waiters.empty() || now < item.next)) continue;
        if (item.sent) ++resent;
        item.step = item.sent ? std::min(item.step * 1.5, 2.0) : base;
        item.next = now + item.step;
        item.sent = true;
        out.push_back(encode_event(stream_, queue_.front().event.seq, item.event));
    }
    // Снимаем подтверждённые всеми и просроченные; просроченные с неподтвердившими — считаем.
    queue_.erase(std::remove_if(queue_.begin(), queue_.end(),
                                [this, now](const Pending& p) {
                                    if (!p.sent) return false;
                                    if (p.waiters.empty()) return true;
                                    if (now - p.posted <= EXPIRE) return false;
                                    ++expired;
                                    return true;
                                }),
                 queue_.end());
    return out;
}

bool EventIn::accept(uint32_t stream, uint32_t first, const Event& event, double now, std::vector<Event>* deliver)
{
    if (!started_ || stream != stream_) {
        // Запоздавший пакет из прошлого потока этого игрока (до перезапуска мода) — не переключаемся на него обратно.
        if (std::find(retired_.begin(), retired_.end(), stream) != retired_.end()) {
            ++duplicates;
            return true;
        }
        if (started_) {
            retired_.push_back(stream_);
            if (retired_.size() > 8) retired_.erase(retired_.begin());
        }
        started_ = true;
        stream_ = stream;
        next_ = 1;
        held_.clear();
        // Подключились посреди чужого потока: всё до first уже подтверждено другими и повторяться не будет.
        if (first && static_cast<int32_t>(event.seq - first) >= 0) next_ = first;
        else next_ = event.seq;
    }
    const int32_t ahead = static_cast<int32_t>(event.seq - next_);
    if (ahead < 0) {
        ++duplicates;
        return true;
    }
    for (const auto& held : held_)
        if (held.seq == event.seq) {
            ++duplicates;
            return true;
        }
    if (held_.size() >= 64) return false;  // слишком далеко вперёд: не подтверждаем, отправитель повторит
    if (held_.empty() && ahead > 0) gap_since_ = now;
    held_.push_back(event);
    std::sort(held_.begin(), held_.end(), [](const Event& a, const Event& b) { return static_cast<int32_t>(a.seq - b.seq) < 0; });
    while (!held_.empty() && held_.front().seq == next_) {
        deliver->push_back(std::move(held_.front()));
        held_.erase(held_.begin());
        ++next_;
        gap_since_ = now;
    }
    return true;
}
void EventIn::flush(double now, std::vector<Event>* deliver)
{
    if (held_.empty() || now - gap_since_ < GAP_WAIT) return;
    skipped += held_.front().seq - next_;
    next_ = held_.front().seq;
    while (!held_.empty() && held_.front().seq == next_) {
        deliver->push_back(std::move(held_.front()));
        held_.erase(held_.begin());
        ++next_;
    }
    gap_since_ = now;
}

std::string encode_damage(const CarDamage& d)
{
    std::string out;
    put(out, static_cast<uint8_t>(KIND_DAMAGE));
    put(out, d.car_id);
    put(out, d.revision);
    put(out, d.engine);
    put(out, d.body);
    put(out, d.tank);
    put(out, d.tyres);
    put(out, d.windows);
    put(out, static_cast<uint8_t>(d.wrecked ? 1 : 0));
    return out;
}
bool decode_damage(const std::string& data, CarDamage* d)
{
    size_t at = 0;
    uint8_t kind = 0, wrecked = 0;
    CarDamage r;
    if (!take(data, at, &kind) || kind != KIND_DAMAGE || !take(data, at, &r.car_id) || !r.car_id || !take(data, at, &r.revision) ||
        !take(data, at, &r.engine) || !take(data, at, &r.body) || !take(data, at, &r.tank) || !take(data, at, &r.tyres) ||
        !take(data, at, &r.windows) || !take(data, at, &wrecked) || at != data.size()) return false;
    if (r.engine < -4000 || r.engine > 1000 || r.body > 1000 || r.tank < -1000 || r.tank > 1000 || wrecked > 1) return false;
    r.wrecked = wrecked == 1;
    *d = r;
    return true;
}
bool damage_changed(const CarDamage& now, const CarDamage& sent)
{
    return now.car_id != sent.car_id || std::abs(now.engine - sent.engine) > 5 || std::abs(now.body - sent.body) > 5 ||
           std::abs(now.tank - sent.tank) > 5 || now.tyres != sent.tyres || now.windows != sent.windows || now.wrecked != sent.wrecked;
}
bool damage_newer(const CarDamage& b, const CarDamage& a)
{
    return b.car_id != a.car_id || static_cast<int16_t>(b.revision - a.revision) > 0;
}
bool damage_repaired(const CarDamage& now, const CarDamage& applied)
{
    // Шина или стекло снова целы, здоровье заметно выросло, или машина больше не взорвана.
    return (applied.tyres & ~now.tyres) || (applied.windows & ~now.windows) || now.engine > applied.engine + 50 ||
           now.body > applied.body + 50 || now.tank > applied.tank + 50 || (applied.wrecked && !now.wrecked);
}

std::string encode_crowd(uint16_t seq, const std::vector<CrowdItem>& items)
{
    std::string out;
    put(out, static_cast<uint8_t>(KIND_CROWD));
    put(out, seq);
    const size_t count = std::min(items.size(), CROWD_MAX);
    put(out, static_cast<uint8_t>(count));
    for (size_t i = 0; i < count; ++i) {
        const auto& item = items[i];
        put(out, item.id);
        put(out, item.model);
        for (float v : item.pos) put_i24(out, v);
        put(out, pack_angle(item.heading));
    }
    return out;
}
bool decode_crowd(const std::string& data, uint16_t* seq, std::vector<CrowdItem>* items)
{
    size_t at = 0;
    uint8_t kind = 0, count = 0;
    uint16_t number = 0;
    if (!take(data, at, &kind) || kind != KIND_CROWD || !take(data, at, &number) || !take(data, at, &count) || count > CROWD_MAX) return false;
    std::vector<CrowdItem> result;
    for (uint8_t i = 0; i < count; ++i) {
        CrowdItem item;
        uint16_t yaw = 0;
        if (!take(data, at, &item.id) || !item.id || !take(data, at, &item.model) || !item.model) return false;
        for (float& v : item.pos) if (!take_i24(data, at, &v)) return false;
        if (!take(data, at, &yaw)) return false;
        item.heading = unpack_angle(yaw);
        result.push_back(item);
    }
    if (at != data.size()) return false;
    *seq = number;
    *items = std::move(result);
    return true;
}
namespace {
float crowd_distance(const float a[3], const float b[3])
{
    const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}
}  // namespace
std::map<int, int> crowd_sources(std::vector<CrowdPlace> players, float radius)
{
    std::sort(players.begin(), players.end(), [](const CrowdPlace& a, const CrowdPlace& b) { return a.member < b.member; });
    std::map<int, int> source;
    std::vector<const CrowdPlace*> sources;
    for (const auto& player : players) {
        int chosen = player.member;
        for (const auto* candidate : sources)
            if (crowd_distance(candidate->pos, player.pos) < radius) { chosen = candidate->member; break; }
        source[player.member] = chosen;
        if (chosen == player.member) sources.push_back(&player);
    }
    return source;
}
std::vector<CrowdItem> crowd_pick(std::vector<CrowdItem> items, const std::vector<CrowdPlace>& points, float range, size_t limit)
{
    auto nearest = [&](const CrowdItem& item) {
        float best = 1e9f;
        for (const auto& point : points) best = std::min(best, crowd_distance(item.pos, point.pos));
        return best;
    };
    std::vector<std::pair<float, CrowdItem>> ranked;
    for (const auto& item : items) {
        const float d = nearest(item);
        if (d <= range) ranked.push_back({d, item});
    }
    std::stable_sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<CrowdItem> out;
    for (size_t i = 0; i < ranked.size() && out.size() < limit; ++i) out.push_back(ranked[i].second);
    return out;
}

std::string encode_parked(const ParkedCar& c)
{
    std::string out;
    put(out, static_cast<uint8_t>(KIND_PARKED));
    put(out, c.id);
    put(out, c.epoch);
    put(out, c.model);
    for (float v : c.pos) put_i24(out, v);
    for (float v : c.rot) put(out, pack_angle(v));
    return out;
}
bool decode_parked(const std::string& data, ParkedCar* c)
{
    size_t at = 0;
    uint8_t kind = 0;
    ParkedCar r;
    if (!take(data, at, &kind) || kind != KIND_PARKED || !take(data, at, &r.id) || !r.id || !take(data, at, &r.epoch) ||
        !take(data, at, &r.model) || !r.model) return false;
    for (float& v : r.pos) if (!take_i24(data, at, &v)) return false;
    for (float& v : r.rot) {
        uint16_t raw = 0;
        if (!take(data, at, &raw)) return false;
        v = unpack_angle(raw);
    }
    if (at != data.size()) return false;
    *c = r;
    return true;
}

std::string encode_world(const WorldState& w)
{
    std::string out;
    put(out, static_cast<uint8_t>(KIND_WORLD));
    put(out, w.seq);
    put(out, w.hour);
    put(out, w.minute);
    put(out, w.second);
    put(out, w.weather_from);
    put(out, w.weather_to);
    put(out, w.blend);
    return out;
}
bool decode_world(const std::string& data, WorldState* w)
{
    size_t at = 0;
    uint8_t kind = 0;
    WorldState r;
    if (!take(data, at, &kind) || kind != KIND_WORLD || !take(data, at, &r.seq) || !take(data, at, &r.hour) || !take(data, at, &r.minute) ||
        !take(data, at, &r.second) || !take(data, at, &r.weather_from) || !take(data, at, &r.weather_to) || !take(data, at, &r.blend) ||
        at != data.size()) return false;
    if (r.hour > 23 || r.minute > 59 || r.second > 59) return false;
    *w = r;
    return true;
}
bool world_newer(const WorldState& b, const WorldState& a) { return static_cast<int16_t>(b.seq - a.seq) > 0; }
int clock_difference(int ours, int host)
{
    int d = (host - ours) % 86400;
    if (d < -43200) d += 86400;
    if (d >= 43200) d -= 86400;
    return d;
}
bool clock_needs_set(int ours, int host) { return std::abs(clock_difference(ours, host)) > CLOCK_SLACK; }

std::string encode_chat(uint32_t id, const std::string& text)
{
    std::string out;
    put(out, static_cast<uint8_t>(KIND_CHAT));
    put(out, id);
    const auto clean = clean_text(text, CHAT_MAX);
    put(out, static_cast<uint8_t>(clean.size()));
    return out + clean;
}
bool decode_chat(const std::string& data, uint32_t* id, std::string* text)
{
    size_t at = 0;
    uint8_t kind = 0, size = 0;
    if (!take(data, at, &kind) || kind != KIND_CHAT || !take(data, at, id) || !take(data, at, &size) ||
        size > CHAT_MAX || at + size != data.size()) return false;
    *text = clean_text(data.substr(at), CHAT_MAX);
    return !text->empty();
}

namespace {
bool take_text(const std::string& in, size_t& at, size_t limit, std::string* out)
{
    uint8_t size = 0;
    if (!take(in, at, &size) || size > limit || at + size > in.size()) return false;
    *out = clean_text(in.substr(at, size), limit);
    at += size;
    return true;
}
bool reply_of(const std::string& packet, uint8_t kind)
{
    return packet.size() >= 5 && std::memcmp(packet.data(), MAGIC, 4) == 0 && static_cast<uint8_t>(packet[4]) == kind;
}
// Запрос what (0 информация, 1 правила, 2 игроки) размером size: сервер отвечает не больше, чем получил.
bool query_raw(const std::string& server, uint8_t what, size_t size, uint8_t reply, int timeout_ms, std::string* answer, int* ping,
    const std::string& body = {})
{
    std::string host;
    uint16_t port = DEFAULT_PORT;
    if (!parse_server(server, &host, &port)) return false;
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return false;
    bool ok = false;
    addrinfo hints{}, *found = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    hints.ai_protocol = IPPROTO_UDP;
    if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &found) == 0 && found) {
        const SOCKET sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (sock != INVALID_SOCKET && connect(sock, found->ai_addr, static_cast<int>(found->ai_addrlen)) == 0) {
            std::string query(MAGIC, 4);
            query += static_cast<char>(0x06);
            query += static_cast<char>(what);
            query += body;
            query.resize(size, '\0');
            const ULONGLONG sent = GetTickCount64();
            // GetTickCount64 шагает по ~16 мс: пинг меряем точным таймером, иначе близкий сервер показывает 0.
            const auto precise = std::chrono::steady_clock::now();
            ::send(sock, query.data(), static_cast<int>(query.size()), 0);
            char buffer[1500];
            for (;;) {
                const ULONGLONG elapsed = GetTickCount64() - sent;
                if (elapsed >= static_cast<ULONGLONG>(timeout_ms)) break;
                fd_set readable;
                FD_ZERO(&readable);
                FD_SET(sock, &readable);
                const long left = static_cast<long>(timeout_ms - static_cast<int>(elapsed));
                timeval wait{left / 1000, (left % 1000) * 1000};
                if (select(0, &readable, nullptr, nullptr, &wait) <= 0) break;
                const int got = recv(sock, buffer, sizeof buffer, 0);
                if (got <= 0) break;
                std::string packet(buffer, static_cast<size_t>(got));
                if (reply_of(packet, reply)) {
                    if (ping) {
                        const auto taken = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - precise).count();
                        *ping = std::max(1, static_cast<int>(taken + 0.5));
                    }
                    *answer = std::move(packet);
                    ok = true;
                    break;
                }
            }
        }
        if (sock != INVALID_SOCKET) closesocket(sock);
        freeaddrinfo(found);
    }
    WSACleanup();
    return ok;
}
}  // namespace

bool decode_info(const std::string& packet, ServerInfo* info)
{
    size_t at = 5;
    uint8_t version = 0, max_members = 0;
    uint16_t sessions = 0, players = 0;
    ServerInfo result;
    uint16_t max_players = 0;
    if (!reply_of(packet, 0x86) || !take(packet, at, &version) || version < 1 || version > 3 || !take(packet, at, &max_members) ||
        !take(packet, at, &sessions) || !take(packet, at, &players) || !take_text(packet, at, 48, &result.name)) return false;
    if (version >= 2 && (!take_text(packet, at, 32, &result.mode) || !take_text(packet, at, 24, &result.language))) return false;
    if (version == 3 && !take(packet, at, &max_players)) return false;
    if (at != packet.size()) return false;
    result.max_members = max_members;
    result.max_players = max_players;
    result.sessions = sessions;
    result.players = players;
    result.ping = info->ping;
    *info = std::move(result);
    return true;
}
bool decode_players(const std::string& packet, int* total, std::vector<PlayerEntry>* players)
{
    size_t at = 5;
    uint16_t all = 0;
    uint8_t count = 0;
    if (!reply_of(packet, 0x87) || !take(packet, at, &all) || !take(packet, at, &count)) return false;
    std::vector<PlayerEntry> result(count);
    for (auto& player : result)
        if (!take_text(packet, at, NICK_MAX, &player.nick) || !take(packet, at, &player.seconds)) return false;
    if (at != packet.size()) return false;
    *total = all;
    *players = std::move(result);
    return true;
}
bool decode_rules(const std::string& packet, Rules* rules)
{
    size_t at = 5;
    uint8_t count = 0;
    if (!reply_of(packet, 0x88) || !take(packet, at, &count)) return false;
    Rules result(count);
    for (auto& rule : result)
        if (!take_text(packet, at, 24, &rule.first) || !take_text(packet, at, 64, &rule.second)) return false;
    if (at != packet.size()) return false;
    *rules = std::move(result);
    return true;
}

bool query_server(const std::string& server, int timeout_ms, ServerInfo* info)
{
    std::string answer;
    int ping = -1;
    if (!query_raw(server, 0, 64, 0x86, timeout_ms, &answer, &ping) || !decode_info(answer, info)) return false;
    info->ping = ping;
    return true;
}
bool query_players(const std::string& server, int timeout_ms, int* total, std::vector<PlayerEntry>* players)
{
    std::string answer;
    return query_raw(server, 2, 1200, 0x87, timeout_ms, &answer, nullptr) && decode_players(answer, total, players);
}
bool query_rules(const std::string& server, int timeout_ms, Rules* rules)
{
    std::string answer;
    return query_raw(server, 1, 512, 0x88, timeout_ms, &answer, nullptr) && decode_rules(answer, rules);
}
namespace {
std::string lobby_head(uint8_t kind, const uint8_t id[16], const uint8_t cookie[4])
{
    std::string out(MAGIC, 4);
    put(out, kind);
    out.append(reinterpret_cast<const char*>(id), 16);
    out.append(reinterpret_cast<const char*>(cookie), 4);
    return out;
}
void put_text(std::string& out, const std::string& text, size_t limit)
{
    const auto clean = clean_text(text, limit);
    put(out, static_cast<uint8_t>(clean.size()));
    out += clean;
}
}  // namespace
std::string encode_listen(const uint8_t id[16], const uint8_t cookie[4], bool voice)
{
    auto out = lobby_head(0x09, id, cookie);
    out += static_cast<char>(voice ? 1 : 0);
    out.resize(32, '\0');
    return out;
}
bool decode_hello(const std::string& packet, uint8_t cookie[4], bool* listening)
{
    if (!reply_of(packet, 0x8A) || packet.size() != 10) return false;
    std::memcpy(cookie, packet.data() + 5, 4);
    *listening = packet[9] != 0;
    return true;
}
std::string encode_say(const uint8_t id[16], const uint8_t cookie[4], const std::string& nick, const std::string& text)
{
    auto out = lobby_head(0x0A, id, cookie);
    put_text(out, nick, NICK_MAX);
    put_text(out, text, 255);
    return out;
}
std::string encode_kill_report(const uint8_t id[16], const uint8_t cookie[4], const std::string& killer, const std::string& victim,
                               uint32_t weapon)
{
    auto out = lobby_head(0x11, id, cookie);
    put_text(out, killer, NICK_MAX);
    put_text(out, victim, NICK_MAX);
    put(out, weapon);
    return out;
}
bool decode_killed(const std::string& packet, uint32_t* seq, uint32_t* time, std::string* killer, std::string* victim, uint32_t* weapon)
{
    size_t at = 5;
    std::string who, whom;
    if (!reply_of(packet, 0x93) || !take(packet, at, seq) || !take(packet, at, time) || !take_text(packet, at, NICK_MAX, &who) ||
        !take_text(packet, at, NICK_MAX, &whom) || !take(packet, at, weapon) || at != packet.size() || whom.empty()) return false;
    *killer = clean_text(who, NICK_MAX);
    *victim = clean_text(whom, NICK_MAX);
    return true;
}
bool decode_line(const std::string& packet, uint32_t* seq, uint32_t* time, std::string* nick, std::string* text)
{
    size_t at = 5;
    std::string who, what;
    if (!reply_of(packet, 0x8B) || !take(packet, at, seq) || !take(packet, at, time) || !take_text(packet, at, NICK_MAX, &who) ||
        !take_text(packet, at, 255, &what) || at != packet.size() || what.empty()) return false;
    *nick = clean_text(who, NICK_MAX);
    *text = clean_text(what, 255);
    return !text->empty();
}
std::string encode_history(const uint8_t id[16], const uint8_t cookie[4], uint32_t before, uint8_t count)
{
    auto out = lobby_head(0x0C, id, cookie);
    put(out, before);
    put(out, count);
    out.resize(32, '\0');
    return out;
}
bool decode_range(const std::string& packet, uint32_t* first, uint32_t* last)
{
    size_t at = 5;
    return reply_of(packet, 0x8E) && packet.size() == 13 && take(packet, at, first) && take(packet, at, last) && *first <= *last;
}
bool decode_denied(const std::string& packet, int* what)
{
    if (!reply_of(packet, 0x8D) || packet.size() != 6) return false;
    *what = static_cast<unsigned char>(packet[5]);
    return true;
}
std::string encode_voice(const uint8_t id[16], const uint8_t cookie[4], uint16_t seq, const std::string& nick, const std::string& frame)
{
    auto out = lobby_head(0x0B, id, cookie);
    put(out, seq);
    put_text(out, nick, NICK_MAX);
    out += frame;
    return out;
}
bool decode_voice(const std::string& packet, uint16_t* speaker, uint16_t* seq, std::string* nick, std::string* frame)
{
    size_t at = 5;
    std::string who;
    if (!reply_of(packet, 0x8C) || !take(packet, at, speaker) || !take(packet, at, seq) || !take_text(packet, at, NICK_MAX, &who) ||
        at >= packet.size() || packet.size() - at > 400) return false;
    *nick = clean_text(who, NICK_MAX);
    *frame = packet.substr(at);
    return true;
}
bool decode_online(const std::string& packet, int* online)
{
    size_t at = 5;
    uint32_t count = 0;
    if (!reply_of(packet, 0x89) || !take(packet, at, &count) || at != packet.size()) return false;
    *online = static_cast<int>(std::min<uint32_t>(count, 9999999));
    return true;
}
bool query_online(const std::string& server, const uint8_t id[16], int timeout_ms, int* online)
{
    std::string answer;
    return query_raw(server, 3, 32, 0x89, timeout_ms, &answer, nullptr, std::string(reinterpret_cast<const char*>(id), 16)) &&
        decode_online(answer, online);
}

std::string encode_skin_get(const uint8_t key[16])
{
    std::string out(MAGIC, 4);
    out += static_cast<char>(0x06);
    out += static_cast<char>(4);
    out.append(reinterpret_cast<const char*>(key), 16);
    out.resize(256, '\0');
    return out;
}
std::string encode_skin_save(const uint8_t key[16], const Skin& skin)
{
    std::string out(MAGIC, 4);
    out += static_cast<char>(0x06);
    out += static_cast<char>(5);
    out.append(reinterpret_cast<const char*>(key), 16);
    put(out, skin.model);
    const size_t count = std::min(skin.look.size(), LOOK_MAX);
    put(out, static_cast<uint8_t>(count));
    for (size_t i = 0; i < count; ++i) put(out, skin.look[i]);
    out.resize(256, '\0');
    return out;
}
bool decode_skin(const std::string& packet, bool* found, Skin* skin)
{
    size_t at = 5;
    uint8_t has = 0, count = 0;
    Skin read;
    if (!reply_of(packet, 0x91) || !take(packet, at, &has) || !take(packet, at, &read.model) || !take(packet, at, &count) ||
        count > LOOK_MAX || packet.size() != at + count * 4u) return false;
    for (uint8_t i = 0; i < count; ++i) {
        uint32_t item = 0;
        if (!take(packet, at, &item)) return false;
        read.look.push_back(item);
    }
    *found = has != 0 && read.model != 0;
    *skin = std::move(read);
    return true;
}
bool decode_saved(const std::string& packet, bool* ok)
{
    if (!reply_of(packet, 0x92) || packet.size() != 6) return false;
    *ok = packet[5] != 0;
    return true;
}
bool query_skin(const std::string& server, const uint8_t key[16], int timeout_ms, bool* found, Skin* skin)
{
    std::string answer;
    const auto request = encode_skin_get(key);
    return query_raw(server, 4, request.size(), 0x91, timeout_ms, &answer, nullptr, request.substr(6)) && decode_skin(answer, found, skin);
}
bool save_skin(const std::string& server, const uint8_t key[16], const Skin& skin, int timeout_ms)
{
    std::string answer;
    bool ok = false;
    const auto request = encode_skin_save(key, skin);
    return query_raw(server, 5, request.size(), 0x92, timeout_ms, &answer, nullptr, request.substr(6)) && decode_saved(answer, &ok) && ok;
}

bool take_auto_connect(AutoConnect* out)
{
    auto read = [](const wchar_t* name) {
        wchar_t value[512];
        const DWORD size = GetEnvironmentVariableW(name, value, static_cast<DWORD>(std::size(value)));
        if (!size || size >= std::size(value)) return std::string();
        const int bytes = WideCharToMultiByte(CP_UTF8, 0, value, static_cast<int>(size), nullptr, 0, nullptr, nullptr);
        std::string text(static_cast<size_t>(std::max(bytes, 0)), '\0');
        WideCharToMultiByte(CP_UTF8, 0, value, static_cast<int>(size), text.data(), bytes, nullptr, nullptr);
        SetEnvironmentVariableW(name, nullptr);  // пароль не достаётся дочерним процессам игры
        return text;
    };
    AutoConnect result;
    result.server = read(L"LEONIX_COOP_SERVER");
    result.nick = clean_text(read(L"LEONIX_COOP_NICK"), NICK_MAX);
    result.password = read(L"LEONIX_COOP_PASSWORD");
    const auto session = read(L"LEONIX_COOP_SESSION");
    result.create = read(L"LEONIX_COOP_CREATE") == "1";
    result.publish = read(L"LEONIX_COOP_PUBLIC") != "0";
    if (session.size() != 6 || session.find_first_not_of("0123456789") != std::string::npos) return false;
    result.session = static_cast<uint32_t>(std::stoul(session));
    std::string host;
    uint16_t port = 0;
    if (!parse_server(result.server, &host, &port) || result.password.empty() || result.session < 100000) return false;
    *out = std::move(result);
    return true;
}

void put_auto_connect(const AutoConnect& in)
{
    auto write = [](const wchar_t* name, const std::string& text) {
        const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
        std::wstring value(static_cast<size_t>(std::max(size, 0)), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), value.data(), size);
        SetEnvironmentVariableW(name, value.c_str());
    };
    write(L"LEONIX_COOP_SERVER", in.server);
    write(L"LEONIX_COOP_NICK", in.nick);
    write(L"LEONIX_COOP_PASSWORD", in.password);
    write(L"LEONIX_COOP_SESSION", std::to_string(in.session));
    write(L"LEONIX_COOP_CREATE", in.create ? "1" : "0");
    write(L"LEONIX_COOP_PUBLIC", in.publish ? "1" : "0");
}

bool Link::start(const std::string& server, bool create, uint32_t session, const std::string& password,
                 const std::string& public_nick)
{
    stop();
    std::string host;
    uint16_t port = DEFAULT_PORT;
    std::lock_guard<std::mutex> guard(lock_);
    status_ = {};
    status_.session = session;
    if (!parse_server(server, &host, &port)) {
        status_.state = State::Failed;
        status_.error = ERR_ADDRESS;
        return false;
    }
    if (!derive_key(password, session, key_, verifier_)) {
        status_.state = State::Failed;
        status_.error = ERR_CRYPTO;
        return false;
    }
    host_ = host;
    public_nick_ = clean_text(public_nick, NICK_MAX);
    port_ = port;
    create_ = create;
    outgoing_.clear();
    incoming_.clear();
    control_.clear();
    owners_.clear();
    where_set_ = false;
    status_.state = State::Connecting;
    quit_ = false;
    thread_ = std::thread(&Link::run, this);
    return true;
}
void Link::stop()
{
    quit_ = true;
    if (thread_.joinable()) thread_.join();
    std::lock_guard<std::mutex> guard(lock_);
    SecureZeroMemory(key_, sizeof key_);
    status_ = {};
    outgoing_.clear();
    incoming_.clear();
}
void predict(const float pos[3], const float vel[3], double age, bool vertical, float out[3])
{
    const float ahead = static_cast<float>(std::clamp(age, 0.0, static_cast<double>(PREDICT_MAX)));
    out[0] = pos[0] + vel[0] * ahead;
    out[1] = pos[1] + vel[1] * ahead;
    out[2] = vertical ? pos[2] + vel[2] * ahead : pos[2];
}
namespace {
float lerp(float a, float b, float t) { return a + (b - a) * t; }
// Угол в градусах по кратчайшей дуге: 350° → 10° идёт через 0°, а не назад через 180°.
float lerp_angle(float a, float b, float t)
{
    float d = std::fmod(b - a, 360.f);
    if (d > 180.f) d -= 360.f;
    if (d < -180.f) d += 360.f;
    return a + d * t;
}
float wrap_angle(float a)
{
    a = std::fmod(a + 180.f, 360.f);
    if (a < 0) a += 360.f;
    return a - 180.f;
}
// Вращение игры (порядок 2): R = Rz(z) · Rx(x) · Ry(y), углы в градусах; x — наклон вперёд, y — крен, z — курс.
struct Quat {
    double w, x, y, z;
};
Quat mul(const Quat& a, const Quat& b)
{
    return {a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z, a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x, a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w};
}
Quat from_euler(const float rot[3])
{
    constexpr double HALF = 3.14159265358979323846 / 360.0;
    const Quat qx{std::cos(rot[0] * HALF), std::sin(rot[0] * HALF), 0, 0};
    const Quat qy{std::cos(rot[1] * HALF), 0, std::sin(rot[1] * HALF), 0};
    const Quat qz{std::cos(rot[2] * HALF), 0, 0, std::sin(rot[2] * HALF)};
    return mul(mul(qz, qx), qy);
}
void to_euler(const Quat& q, float rot[3])
{
    constexpr double DEG = 180.0 / 3.14159265358979323846;
    // Нужные элементы матрицы поворота: R21 = sin x, R20 = −cos x sin y, R22 = cos x cos y, R01 = −sin z cos x, R11 = cos z cos x.
    const double r21 = 2 * (q.y * q.z + q.w * q.x), r20 = 2 * (q.x * q.z - q.w * q.y), r22 = 1 - 2 * (q.x * q.x + q.y * q.y);
    const double r01 = 2 * (q.x * q.y - q.w * q.z), r11 = 1 - 2 * (q.x * q.x + q.z * q.z);
    rot[0] = static_cast<float>(std::asin(std::clamp(r21, -1.0, 1.0)) * DEG);
    rot[1] = static_cast<float>(std::atan2(-r20, r22) * DEG);
    rot[2] = static_cast<float>(std::atan2(-r01, r11) * DEG);
}
}  // namespace

void rotation_slerp(const float from[3], const float to[3], float t, float out[3])
{
    Quat a = from_euler(from), b = from_euler(to);
    double dot = a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z;
    if (dot < 0) b = {-b.w, -b.x, -b.y, -b.z}, dot = -dot;  // кратчайший путь
    double ka = 1 - t, kb = t;
    if (dot < 0.9995) {
        const double angle = std::acos(std::clamp(dot, -1.0, 1.0)), sine = std::sin(angle);
        ka = std::sin((1 - t) * angle) / sine;
        kb = std::sin(t * angle) / sine;
    }
    Quat q{ka * a.w + kb * b.w, ka * a.x + kb * b.x, ka * a.y + kb * b.y, ka * a.z + kb * b.z};
    const double norm = std::sqrt(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
    if (norm < 1e-9) {
        for (int i = 0; i < 3; ++i) out[i] = to[i];
        return;
    }
    q = {q.w / norm, q.x / norm, q.y / norm, q.z / norm};
    to_euler(q, out);
}

namespace {
// Кривая Эрмита: проходит через оба снимка с их скоростями — машина не «ломается» на поворотах между снимками.
float hermite(float p0, float v0, float p1, float v1, float span, float t)
{
    const float t2 = t * t, t3 = t2 * t;
    return (2 * t3 - 3 * t2 + 1) * p0 + (t3 - 2 * t2 + t) * span * v0 + (-2 * t3 + 3 * t2) * p1 + (t3 - t2) * span * v1;
}
bool same_car(const PlayerState& a, const PlayerState& b)
{
    return (a.flags & FLAG_VEHICLE) && (b.flags & FLAG_VEHICLE) && a.car_model == b.car_model;
}
void pose_of(const PlayerState& s, Pose* out)
{
    for (int i = 0; i < 3; ++i) {
        out->pos[i] = s.pos[i];
        out->car_pos[i] = s.car_pos[i];
        out->car_rot[i] = s.car_rot[i];
        out->car_vel[i] = s.car_vel[i];
        out->vel[i] = 0;
    }
    out->heading = s.heading;
    out->speed = s.speed;
    out->in_car = (s.flags & FLAG_VEHICLE) != 0;
}
}  // namespace

void Interpolator::reset() { *this = Interpolator(); }

double Interpolator::target_delay() const
{
    // Интервал между кадрами плюс запас на неровность прихода: при 15 кадрах/с и ровной сети ≈ 0.08 с.
    return std::clamp(interval_ + tuned(TUNE_JITTER_K) * jitter_ + 0.01, static_cast<double>(tuned(TUNE_DELAY_MIN)), DELAY_MAX);
}

bool Interpolator::push(const PlayerState& state, uint32_t sent_ms, double arrived)
{
    // Часы друга прыгнули больше чем на 10 с (перезапуск игры, другой компьютер под тем же номером): начинаем заново.
    if (started_ && std::abs(static_cast<int32_t>(sent_ms - last_ms_)) > 10000) reset();
    if (!started_) {
        started_ = true;
        base_ = 0;
        last_ms_ = sent_ms;
    }
    // Развёртка 32-битных часов: разница со знаком переживает переход через 0.
    const int32_t step = static_cast<int32_t>(sent_ms - last_ms_);
    const double sent = base_ + step / 1000.0;
    if (step > 0) {
        base_ = sent;
        last_ms_ = sent_ms;
    }
    if (!frames_.empty() && sent <= frames_.front().sent) return false;
    for (const auto& frame : frames_)
        if (frame.sent == sent) return false;
    // Смещение часов: самый быстрый путь за последние кадры. Задержка в очередях сети к нему добавляется сверху.
    offsets_.push_back(arrived - sent);
    if (offsets_.size() > 64) offsets_.erase(offsets_.begin());
    const double fastest = *std::min_element(offsets_.begin(), offsets_.end());
    if (frames_.empty()) offset_ = fastest;
    else {
        const double late = std::max(0.0, (arrived - sent) - fastest);
        jitter_ += (late - jitter_) / 8;  // как в RFC 3550: сглаживание 1/8
        offset_ = fastest;
        const double gap = sent - frames_.back().sent;
        if (gap > 0.005 && gap < 0.5) interval_ += (gap - interval_) / 8;
    }
    Frame frame{sent, state};
    auto at = std::upper_bound(frames_.begin(), frames_.end(), sent, [](double t, const Frame& f) { return t < f.sent; });
    frames_.insert(at, std::move(frame));
    if (frames_.size() > KEEP) frames_.erase(frames_.begin());
    return true;
}

// Копия шла наугад, а потом пришли настоящие кадры: точка, по которой её надо вести, прыгает назад. Вместо
// прыжка запоминаем разницу между тем, где копия была (плюс шаг по скорости), и новой точкой, и гасим её
// за BLEND_TIME. В обычном движении поправки нет — копия идёт точно по кадрам. Больше BLEND_MAX — переносим сразу.
bool Interpolator::sample(double now, double dt, Pose* out)
{
    if (!sample_raw(now, dt, out)) return false;
    const bool car = out->in_car;
    const double newest = frames_.back().sent;
    const bool fresh = newest != newest_;
    newest_ = newest;
    const float step = static_cast<float>(std::clamp(dt, 0.0, 0.1));
    const float fade = std::exp(-step / tuned(TUNE_BLEND_TIME));
    if (!shown_ || car != shown_car_) {
        for (float& v : fix_pos_) v = 0;
        for (float& v : fix_rot_) v = 0;
        fix_heading_ = 0;
    } else {
        for (int i = 0; i < 3; ++i) fix_pos_[i] *= fade, fix_rot_[i] *= fade;
        fix_heading_ *= fade;
        if (shown_extra_ && fresh) {
            float gap = 0;
            float want[3];
            for (int i = 0; i < 3; ++i) {
                want[i] = shown_pos_[i] + out->vel[i] * step - out->pos[i];
                gap += want[i] * want[i];
            }
            if (std::sqrt(gap) < BLEND_MAX) {
                for (int i = 0; i < 3; ++i) fix_pos_[i] = want[i];
                fix_heading_ = lerp_angle(out->heading, shown_heading_, 1.f) - out->heading;
                for (int i = 0; i < 3; ++i) fix_rot_[i] = lerp_angle(out->car_rot[i], shown_rot_[i], 1.f) - out->car_rot[i];
            } else {
                for (int i = 0; i < 3; ++i) fix_pos_[i] = fix_rot_[i] = 0;
                fix_heading_ = 0;
            }
        }
    }
    for (int i = 0; i < 3; ++i) {
        out->pos[i] += fix_pos_[i];
        out->car_rot[i] = wrap_angle(out->car_rot[i] + fix_rot_[i]);
        shown_pos_[i] = out->pos[i];
        shown_rot_[i] = out->car_rot[i];
    }
    out->heading = out->heading + fix_heading_;
    if (out->heading < 0) out->heading += 360.f;
    if (out->heading >= 360.f) out->heading -= 360.f;
    shown_heading_ = out->heading;
    shown_extra_ = out->extrapolated;
    shown_car_ = car;
    shown_ = true;
    return true;
}

bool Interpolator::sample_raw(double now, double dt, Pose* out)
{
    if (frames_.empty()) return false;
    // Задержка меняется плавно (до 5% времени): копия не дёргается при её подстройке.
    const double target = target_delay();
    // Поправка часов тоже плавная: применённая разом, она двигает всю цель скачком (20 мс на 35 м/с — это 0,7 м).
    // Разница больше четверти секунды — это уже не дрожание сети, берём сразу.
    if (!sampled_) delay_ = target, used_offset_ = offset_;
    else {
        const double limit = 0.05 * std::max(dt, 0.0);
        delay_ += std::clamp(target - delay_, -limit, limit);
        if (std::fabs(offset_ - used_offset_) > 0.25) used_offset_ = offset_;
        else used_offset_ += std::clamp(offset_ - used_offset_, -limit, limit);
    }
    sampled_ = true;
    const double at = now - used_offset_ - delay_;  // момент на часах отправителя, который показываем
    // Старые кадры, которые уже не понадобятся, убираем. Слева оставляем два: один — опора, второй — для
    // касательной кривой пешехода.
    while (frames_.size() > 3 && frames_[2].sent <= at) frames_.erase(frames_.begin());
    const Frame& first = frames_.front();
    if (frames_.size() == 1 || at <= first.sent) {
        pose_of(first.state, out);
        out->extrapolated = false;
        if (at > first.sent) {
            // Один кадр и время ушло вперёд: продолжаем по скорости машины (у пешехода скорости нет).
            const float ahead = static_cast<float>(std::min(at - first.sent, static_cast<double>(tuned(TUNE_PREDICT_CAR))));
            for (int i = 0; i < 3; ++i) out->car_pos[i] += first.state.car_vel[i] * ahead;
            out->extrapolated = true;
        }
        return true;
    }
    // Пара кадров вокруг показываемого момента; новее последнего ничего нет — два последних, и продолжаем по ним.
    size_t ia = 0;
    while (ia + 2 < frames_.size() && frames_[ia + 1].sent <= at) ++ia;
    const Frame* a = &frames_[ia];
    const Frame* b = &frames_[ia + 1];
    const bool beyond = at > b->sent;
    const float span = static_cast<float>(b->sent - a->sent);
    const double clamped = beyond ? std::min(at, b->sent + static_cast<double>(tuned(TUNE_PREDICT_CAR))) : at;
    const float t = static_cast<float>((clamped - a->sent) / span);  // 0..1 между кадрами, >1 — продолжение
    const auto& sa = a->state;
    const auto& sb = b->state;
    pose_of(sb, out);
    out->extrapolated = beyond && at > b->sent;
    const bool walk = span > 0.005f && span < 1.f;
    // Пешеход — по кривой Эрмита с касательными по соседним кадрам (Катмулл — Ром для неравных промежутков):
    // на поворотах копия идёт дугой, а не ломаной. Соседа нет — касательная по самой паре, то есть прямая.
    auto tangent = [&](size_t k, int i) {
        const size_t lo = k > 0 ? k - 1 : k, hi = k + 1 < frames_.size() ? k + 1 : k;
        const double gap = frames_[hi].sent - frames_[lo].sent;
        if (hi == lo || gap <= 0.005 || gap > 1.0) return 0.f;
        return static_cast<float>((frames_[hi].state.pos[i] - frames_[lo].state.pos[i]) / gap);
    };
    const bool same_place = !((sa.flags ^ sb.flags) & FLAG_VEHICLE);
    // Наугад пешеход не идёт прямо с полной скоростью, а плавно тормозит: путь v·τ·(1 − e^(−Δt/τ)) — не дальше v·τ.
    // Пешеход наугад — недолго: он поворачивает резко, и прямая быстро уводит копию не туда.
    const float walk_glide = tuned(TUNE_WALK_GLIDE);
    const float glide = beyond ? walk_glide * (1.f - std::exp(-(t - 1) * span / walk_glide)) : 0.f;
    for (int i = 0; i < 3; ++i) {
        out->vel[i] = walk ? (sb.pos[i] - sa.pos[i]) / span : 0.f;
        if (beyond) out->pos[i] = sb.pos[i] + out->vel[i] * glide;
        else if (walk && same_place) out->pos[i] = hermite(sa.pos[i], tangent(ia, i), sb.pos[i], tangent(ia + 1, i), span, t);
        else out->pos[i] = lerp(sa.pos[i], sb.pos[i], t);
    }
    if (!beyond) {
        out->heading = lerp_angle(sa.heading, sb.heading, t);
        out->speed = lerp(sa.speed, sb.speed, t);
    }
    if (same_car(sa, sb)) {
        for (int i = 0; i < 3; ++i) {
            if (beyond) out->car_pos[i] = sb.car_pos[i] + sb.car_vel[i] * (t - 1) * span;
            else {
                out->car_pos[i] = hermite(sa.car_pos[i], sa.car_vel[i], sb.car_pos[i], sb.car_vel[i], span, t);
                out->car_vel[i] = lerp(sa.car_vel[i], sb.car_vel[i], t);
            }
        }
        // Вращение — через кватернионы: кратчайший поворот между кадрами, без кувырков на переворотах и прыжках.
        // Дальше последнего кадра поворот продолжается с той же скоростью вращения (раньше он замирал, и с приходом
        // кадра машина рывком доворачивалась).
        if (!beyond || walk) rotation_slerp(sa.car_rot, sb.car_rot, t, out->car_rot);
    } else if (!beyond && t < 1 && ((sa.flags ^ sb.flags) & FLAG_VEHICLE)) {
        // Сел в машину или вышел: машину до следующего кадра оставляем как была, без смешивания.
        for (int i = 0; i < 3; ++i) {
            out->car_pos[i] = sa.car_pos[i];
            out->car_rot[i] = sa.car_rot[i];
            out->car_vel[i] = sa.car_vel[i];
        }
    }
    return true;
}

void RttHistory::add(double now, int rtt)
{
    if (rtt < 0 || now < next_) return;
    next_ = now + 0.5;
    values_.push_back(rtt);
    if (values_.size() > KEEP) values_.erase(values_.begin());
}
int RttHistory::min() const { return values_.empty() ? -1 : *std::min_element(values_.begin(), values_.end()); }
int RttHistory::max() const { return values_.empty() ? -1 : *std::max_element(values_.begin(), values_.end()); }
int RttHistory::average() const
{
    if (values_.empty()) return -1;
    long long sum = 0;
    for (int v : values_) sum += v;
    return static_cast<int>((sum + static_cast<long long>(values_.size()) / 2) / static_cast<long long>(values_.size()));
}
bool is_teleport(const float from[3], const float to[3], double seconds)
{
    const float dx = to[0] - from[0], dy = to[1] - from[1], dz = to[2] - from[2];
    const double length = std::sqrt(dx * dx + dy * dy + dz * dz);
    return length > 30 && length / std::max(seconds, 0.05) > 150;
}
bool ClaimBook::accept(uint32_t car_id, uint16_t epoch, int member)
{
    if (!car_id) return true;
    for (auto& claim : claims_) {
        if (claim.id != car_id) continue;
        if (claim.member != member && !claim_wins(epoch, member, claim.epoch, claim.member)) return false;
        claim.epoch = epoch;
        claim.member = member;
        return true;
    }
    claims_.push_back({car_id, epoch, member});
    if (claims_.size() > 256) claims_.erase(claims_.begin());
    return true;
}
void ClaimBook::force(uint32_t car_id, uint16_t epoch, int member)
{
    if (!car_id) return;
    forget_object(car_id);
    claims_.push_back({car_id, epoch, member});
    if (claims_.size() > 256) claims_.erase(claims_.begin());
}
void ClaimBook::forget_object(uint32_t car_id)
{
    claims_.erase(std::remove_if(claims_.begin(), claims_.end(), [car_id](const Claim& c) { return c.id == car_id; }), claims_.end());
}
void ClaimBook::forget(int member)
{
    claims_.erase(std::remove_if(claims_.begin(), claims_.end(), [member](const Claim& c) { return c.member == member; }), claims_.end());
}
int ClaimBook::owner(uint32_t car_id) const
{
    for (const auto& claim : claims_)
        if (claim.id == car_id) return claim.member;
    return -1;
}
bool LifeGuard::update(bool reported_dead, double now, bool* corrected)
{
    if (corrected) *corrected = false;
    if (now < locked_) {
        if (corrected) *corrected = reported_dead != dead_;
        return dead_;
    }
    if (reported_dead) {
        if (!dead_) since_ = now;
        dead_ = true;
    } else if (dead_) {
        if (now - since_ >= RESPAWN_MIN) dead_ = false;
        else if (corrected) *corrected = true;
    }
    return dead_;
}

uint32_t make_car_id(int member, uint16_t counter)
{
    return (static_cast<uint32_t>(member & 0xFFFF) << 16) | (counter ? counter : 1);
}
bool claim_wins(uint16_t epoch_a, int member_a, uint16_t epoch_b, int member_b)
{
    const int16_t ahead = static_cast<int16_t>(epoch_a - epoch_b);
    if (ahead) return ahead > 0;
    return member_a < member_b;
}

namespace {
const TuneRange TUNE_TABLE[TUNE_COUNT] = {
    {"delay_min", 0.05f, 0.03f, 0.15f},   {"jitter_k", 2.5f, 1.f, 4.f},       {"predict_car", 0.25f, 0.05f, 0.5f},
    {"walk_glide", 0.12f, 0.03f, 0.3f},   {"blend_time", 0.2f, 0.05f, 0.5f},  {"car_gain", 1.8f, 0.5f, 3.f},
    {"car_bias", 0.8f, 0.f, 1.5f},        {"car_snap", 4.f, 3.f, 10.f},       {"near_rate", 30.f, 10.f, 30.f},
    {"walk_lead", 0.4f, 0.1f, 0.8f},      {"walk_stuck", 1.5f, 0.5f, 3.f},    {"walk_pull", 8.f, 2.f, 15.f},
};
float tune_now[TUNE_COUNT] = {0.05f, 2.5f, 0.25f, 0.12f, 0.2f, 1.8f, 0.8f, 4.f, 30.f, 0.4f, 1.5f, 8.f};
uint32_t tune_set_now = 0;
}  // namespace

const TuneRange& tune_range(int id) { return TUNE_TABLE[std::clamp(id, 0, TUNE_COUNT - 1)]; }
float tuned(TuneId id) { return tune_now[id]; }
uint32_t tuning_set() { return tune_set_now; }
void reset_tuning()
{
    for (int i = 0; i < TUNE_COUNT; ++i) tune_now[i] = TUNE_TABLE[i].value;
    tune_set_now = 0;
}
void set_tuning(const std::vector<std::pair<uint8_t, float>>& values, uint32_t set)
{
    reset_tuning();  // чего нет в наборе — по умолчанию
    for (const auto& item : values) {
        if (item.first >= TUNE_COUNT || !std::isfinite(item.second)) continue;
        const auto& range = TUNE_TABLE[item.first];
        tune_now[item.first] = std::clamp(item.second, range.low, range.high);
    }
    tune_set_now = set;
}

bool same_ride(const float seen[3], const float real[3], float speed, bool seated)
{
    const float dx = seen[0] - real[0], dy = seen[1] - real[1], dz = seen[2] - real[2];
    const float limit = 6.f + 0.8f * std::clamp(speed, 0.f, 100.f);
    return std::sqrt(dx * dx + dy * dy + dz * dz) < (seated ? 2.f * limit + 4.f : limit);
}
bool car_beyond_physics(bool was_beyond, float distance) { return distance > (was_beyond ? PHYSICS_ENTER : PHYSICS_LEAVE); }
bool car_stalled(CarStall& s, const float current[3], float asked_speed, bool on_wheels, double now, float dt)
{
    if (now < s.until) {
        s.seen = false;
        return true;
    }
    const float moved = std::sqrt((current[0] - s.last[0]) * (current[0] - s.last[0]) + (current[1] - s.last[1]) * (current[1] - s.last[1]) +
                                  (current[2] - s.last[2]) * (current[2] - s.last[2]));
    const bool hangs = s.seen && !on_wheels && asked_speed > 3.f && moved < 0.05f * asked_speed * dt;
    s.still = hangs ? s.still + dt : 0.f;
    s.seen = true;
    for (int i = 0; i < 3; ++i) s.last[i] = current[i];
    if (s.still < STALL_AFTER) return false;
    s.still = 0;
    s.seen = false;
    s.until = now + STALL_HOLD;
    return true;
}
double motion_step(double wall, double game)
{
    return game > 0 && std::fabs(game - wall) <= std::max(0.3 * wall, 0.02) ? game : wall;
}
float car_snap_distance(float speed) { return tuned(TUNE_CAR_SNAP) + 0.2f * std::max(speed, 0.f); }

DriveCommand car_drive(CarDrive& d, const float target[3], const float target_velocity[3], const float current[3], double now, float dt)
{
    DriveCommand out;
    dt = std::clamp(dt, 0.001f, DRIVE_STEP_MAX);
    float error[3];
    for (int i = 0; i < 3; ++i) error[i] = target[i] - current[i];
    const float flat = std::hypot(error[0], error[1]);
    out.error = std::sqrt(flat * flat + error[2] * error[2]);
    // Скорость, с которой ехать до следующего кадра: присланная на этот момент плюс половина её изменения за кадр —
    // иначе на повороте команда отстаёт на кадр и копию выносит наружу. Кадры кончились и цель замерла, а присланная
    // скорость ещё большая — копия плавно, за 0.3 с, сбрасывает ход: не уезжает вперёд и не встаёт колом.
    float feed[3] = {target_velocity[0], target_velocity[1], target_velocity[2]};
    if (d.started) {
        const float sent_now = std::hypot(target_velocity[0], target_velocity[1]);
        const float moved = std::hypot(target[0] - d.last_target[0], target[1] - d.last_target[1]) / dt;
        const bool frozen = sent_now > 1.f && moved < 0.5f * sent_now;
        d.pace = std::clamp(d.pace + (frozen ? -dt / 0.35f : dt / 0.25f), 0.f, 1.f);
        for (int i = 0; i < 3; ++i) {
            const float change = target_velocity[i] - d.last_velocity[i];
            if (!frozen) {
                if (std::fabs(change) < 1.f + 30.f * dt) feed[i] += 0.5f * change;
                // На 70% берём то, как цель правда сдвинулась за кадр: присланная скорость и путь цели расходятся, и
                // на большой скорости копия отставала на метры (прогон записи из игры: 1,7 м → 0,6 м).
                // Сразу после затора цель догоняет рывком — тогда по пути не меряем (пока pace не вернулся к 1).
                const float rate = (target[i] - d.last_target[i]) / dt;
                if (d.pace >= 1.f && std::fabs(rate - feed[i]) < 8.f + 0.25f * sent_now)
                    feed[i] += DRIVE_PATH_SHARE * (rate - feed[i]);
            }
            feed[i] *= d.pace;
        }
    }
    const float speed = std::hypot(feed[0], feed[1]);
    // Что игра сделала с нашей прошлой командой: долго не проезжаем и близко — копию что-то держит или толкнуло.
    // Среднее за ~0.2 с: один неровный кадр (при 13 FPS это обычное дело) ударом не считается.
    if (d.started && d.command_valid) {
        const float blend = -std::expm1(-dt / 0.2f);
        for (int i = 0; i < 2; ++i) d.lost[i] += blend * (d.command[i] - (current[i] - d.last_pos[i]) / dt - d.lost[i]);
        if (std::hypot(d.lost[0], d.lost[1]) > 4.f + 0.3f * speed) d.contact_until = now + CONTACT_HOLD;
    }
    out.contact = now < d.contact_until;
    const bool first = !d.started;
    d.started = true;
    for (int i = 0; i < 3; ++i) d.last_pos[i] = current[i], d.last_target[i] = target[i], d.last_velocity[i] = target_velocity[i];

    auto stop = [&] {
        d.carry[0] = d.carry[1] = 0;
        d.lost[0] = d.lost[1] = 0;
        d.command_valid = false;
    };
    const bool far_off = flat > car_snap_distance(speed) || std::fabs(error[2]) > 3.f;
    if (first || (far_off && now - d.snapped_at >= SNAP_PAUSE)) {
        out.place = true;
        out.snap = !first;
        if (!first) d.snapped_at = now;
        d.resting = false;
        d.contact_until = 0;
        out.contact = false;
        for (int i = 0; i < 3; ++i) out.velocity[i] = target_velocity[i], d.last_pos[i] = target[i];
        stop();
        return out;
    }
    const float sent = std::hypot(target_velocity[0], target_velocity[1]);
    if (d.resting) {
        if (std::max(speed, sent) > REST_LEAVE_SPEED || flat > REST_LEAVE_GAP || std::fabs(error[2]) > 0.8f) d.resting = false;
    } else if (sent < REST_ENTER_SPEED && speed < REST_ENTER_SPEED && flat < REST_ENTER_GAP && std::fabs(error[2]) < 0.4f) {
        d.resting = true;
        out.place = true;  // один раз ставим ровно и дальше не трогаем
        for (int i = 0; i < 3; ++i) d.last_pos[i] = target[i];
    }
    if (d.resting) {
        out.rest = true;
        stop();
        return out;
    }
    // На очень длинном кадре поправка не больше 0.8 ошибки за кадр, иначе копию проносит мимо цели.
    // После затора (pace < 1) догоняем мягче, чтобы возврат не выглядел рывком.
    const float wanted = d.pace < 1.f ? 1.8f : DRIVE_GAIN;
    const float gain = std::min(wanted, 0.8f / dt) * (out.contact ? 0.35f : 1.f);
    const float limit = out.contact ? 2.f : 4.f + 0.25f * speed;
    // Накопленная поправка добирает то, что игра недодаёт постоянно (трение, тормоза). Считается вдоль и поперёк
    // хода, поэтому поворачивается вместе с машиной. Копим только на ходу, при малой ошибке и без ударов.
    float along[2] = {1, 0};
    if (speed > 1.f) along[0] = feed[0] / speed, along[1] = feed[1] / speed;
    const float side[2] = {-along[1], along[0]};
    const float gap[2] = {error[0] * along[0] + error[1] * along[1], error[0] * side[0] + error[1] * side[1]};
    for (int i = 0; i < 2; ++i) {
        if (out.contact) d.carry[i] = 0;
        else if (flat > 2.f || speed <= 1.f) d.carry[i] *= std::exp(-3.f * dt);
        else d.carry[i] = std::clamp(d.carry[i] + tuned(TUNE_CAR_BIAS) * gap[i] * dt, -3.f, 3.f);
    }
    for (int i = 0; i < 3; ++i) {
        out.velocity[i] = feed[i] + std::clamp(gain * error[i], -limit, limit);
        if (i < 2) out.velocity[i] += along[i] * d.carry[0] + side[i] * d.carry[1];
        d.command[i] = out.velocity[i];
    }
    d.command_valid = true;
    return out;
}
uint64_t loss_gap(uint64_t previous, uint64_t next)
{
    return next > previous + 1 && next - previous <= 1001 ? next - previous - 1 : 0;
}
int jitter_step(int jitter, int previous_rtt, int rtt)
{
    if (previous_rtt < 0 || rtt < 0) return jitter;
    const int delta = rtt > previous_rtt ? rtt - previous_rtt : previous_rtt - rtt;
    return jitter + (delta - jitter) / 8;
}
double RateMeter::update(double now, uint64_t total)
{
    if (at_ < 0 || total < total_) {
        at_ = now;
        total_ = total;
        rate_ = 0;
    } else if (now - at_ >= 1) {
        rate_ = (total - total_) / (now - at_);
        at_ = now;
        total_ = total;
    }
    return rate_;
}

Status Link::status()
{
    std::lock_guard<std::mutex> guard(lock_);
    return status_;
}
void Link::send(const std::string& plain, bool nearby)
{
    std::lock_guard<std::mutex> guard(lock_);
    if (status_.state != State::Online) return;
    if (outgoing_.size() >= 64) {
        outgoing_.pop_front();
        ++status_.traffic.queue_drops;
    }
    outgoing_.push_back({plain, nearby});
}
void Link::where(const float pos[3])
{
    std::lock_guard<std::mutex> guard(lock_);
    for (int i = 0; i < 3; ++i)
        where_[i] = static_cast<int32_t>(std::lround(std::clamp(std::isfinite(pos[i]) ? pos[i] : 0.f, -100000.f, 100000.f)));
    where_set_ = true;
}
void Link::claim(uint32_t object, uint8_t flags, uint16_t epoch, const float pos[3])
{
    std::lock_guard<std::mutex> guard(lock_);
    if (status_.state != State::Online || !object || control_.size() >= 64) return;
    std::string body;
    put(body, object);
    put(body, flags);
    put(body, epoch);
    for (int i = 0; i < 3; ++i)
        put(body, static_cast<int32_t>(std::lround(std::clamp(std::isfinite(pos[i]) ? pos[i] : 0.f, -100000.f, 100000.f))));
    control_.push_back({P_CLAIM, body});
}
void Link::report(const std::string& text)
{
    std::lock_guard<std::mutex> guard(lock_);
    if (status_.state != State::Online || text.empty() || control_.size() >= 64) return;
    std::string body;
    put(body, static_cast<uint16_t>(std::min<size_t>(text.size(), 1000)));
    control_.push_back({P_REPORT, body + text.substr(0, 1000)});
}
bool Link::tuning(uint32_t* set, std::vector<std::pair<uint8_t, float>>* values)
{
    std::lock_guard<std::mutex> guard(lock_);
    if (!tune_new_) return false;
    tune_new_ = false;
    *set = tune_set_;
    *values = tune_;
    return true;
}

std::vector<OwnerNote> Link::owners()
{
    std::lock_guard<std::mutex> guard(lock_);
    std::vector<OwnerNote> out;
    out.swap(owners_);
    return out;
}
double steady_seconds()
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::vector<Message> Link::receive()
{
    std::lock_guard<std::mutex> guard(lock_);
    std::vector<Message> out(std::make_move_iterator(incoming_.begin()), std::make_move_iterator(incoming_.end()));
    incoming_.clear();
    return out;
}
void Link::finish(Error error)
{
    std::lock_guard<std::mutex> guard(lock_);
    status_.state = State::Failed;
    status_.error = error;
    status_.members.clear();
}

void Link::run()
{
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return finish(ERR_SOCKET);
    struct Cleanup { ~Cleanup() { WSACleanup(); } } cleanup;
    addrinfo hints{}, *found = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    hints.ai_protocol = IPPROTO_UDP;
    if (getaddrinfo(host_.c_str(), std::to_string(port_).c_str(), &hints, &found) != 0 || !found) return finish(ERR_ADDRESS);
    const SOCKET sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    const bool connected = sock != INVALID_SOCKET && connect(sock, found->ai_addr, static_cast<int>(found->ai_addrlen)) == 0;
    freeaddrinfo(found);
    if (!connected) {
        if (sock != INVALID_SOCKET) closesocket(sock);
        return finish(ERR_SOCKET);
    }
    Cipher cipher;
    uint32_t epoch = 0;
    if (!cipher.init(key_) || !random_bytes(&epoch, sizeof epoch)) {
        closesocket(sock);
        return finish(ERR_CRYPTO);
    }
    uint32_t session = 0;
    {
        std::lock_guard<std::mutex> guard(lock_);
        session = status_.session;
    }
    uint64_t counter = 0, near_counter = 0;
    // Кадры движения (NEAR) — отдельный поток со своим счётчиком: сервер пропускает часть из них дальним
    // игрокам, и эти пропуски не должны считаться потерями и мешать проверке повторов основного потока.
    const uint32_t near_epoch = epoch ^ 0x80000000u;
    struct Peer { uint32_t epoch = 0; uint64_t counter = 0; };
    Peer peers[256], near_peers[256];
    int member = 0;
    bool online = false;
    const ULONGLONG started = GetTickCount64();
    ULONGLONG hello_at = 0, ping_at = 0, where_at = 0, heard = started;
    // Счётчики трафика копятся здесь и раз в цикл переносятся в status_ (одна блокировка вместо блокировки на пакет).
    Traffic traffic;
    auto raw = [&](const std::string& packet) {
        if (::send(sock, packet.data(), static_cast<int>(packet.size()), 0) > 0) {
            ++traffic.packets_out;
            traffic.bytes_out += packet.size() + 28;  // плюс заголовки IP и UDP
        }
    };
    auto hello = [&] {
        auto packet = header(create_ ? P_CREATE : P_JOIN, session);
        packet.append(reinterpret_cast<const char*>(verifier_), 32);
        raw(packet);
    };
    Error failure = ERR_NONE;
    char buffer[2048];
    while (!quit_ && failure == ERR_NONE) {
        const ULONGLONG now = GetTickCount64();
        if (!member && now - started > 10000) { failure = ERR_TIMEOUT; break; }
        if (member && now - heard > 45000) { failure = ERR_LOST; break; }
        if (!online) {
            if (now - hello_at >= 1000) { hello(); hello_at = now; }
        } else {
            if (now - ping_at >= 2000) {
                auto packet = header(P_PING, session);
                put(packet, static_cast<uint8_t>(member));
                put(packet, static_cast<uint32_t>(now));
                raw(packet);
                ping_at = now;
            }
            std::deque<std::pair<std::string, bool>> pending;
            std::deque<std::pair<uint8_t, std::string>> control;
            bool where_due = false;
            int32_t place[3]{};
            {
                std::lock_guard<std::mutex> guard(lock_);
                pending.swap(outgoing_);
                control.swap(control_);
                if (where_set_ && now - where_at >= 1000) {
                    where_due = true;
                    std::copy(where_, where_ + 3, place);
                    where_at = now;
                }
                status_.server_alive = now - heard < 15000;
                traffic.jitter = status_.traffic.jitter;
                traffic.queue_drops = status_.traffic.queue_drops;
                status_.traffic = traffic;
            }
            if (where_due) {
                auto packet = header(P_WHERE, session);
                put(packet, static_cast<uint8_t>(member));
                for (int32_t v : place) put(packet, v);
                raw(packet);
            }
            for (const auto& item : control) {
                auto packet = header(item.first, session);
                put(packet, static_cast<uint8_t>(member));
                raw(packet + item.second);
            }
            for (const auto& item : pending) {
                auto packet = header(item.second ? P_NEAR : P_DATA, session);
                put(packet, static_cast<uint8_t>(member));
                std::string blob;
                const bool sealed = item.second ? cipher.seal(packet, near_epoch, ++near_counter, item.first, &blob)
                                                : cipher.seal(packet, epoch, ++counter, item.first, &blob);
                if (sealed) raw(packet + blob);
            }
        }
        fd_set readable;
        FD_ZERO(&readable);
        FD_SET(sock, &readable);
        timeval wait{0, 15000};
        if (select(0, &readable, nullptr, nullptr, &wait) <= 0) continue;
        for (;;) {
            u_long available = 0;
            if (ioctlsocket(sock, FIONREAD, &available) != 0 || !available) break;
            const int size = recv(sock, buffer, sizeof buffer, 0);
            if (size < 6 || std::memcmp(buffer, MAGIC, 4) != 0) {
                if (size <= 0) break;
                continue;
            }
            const std::string packet(buffer, static_cast<size_t>(size));
            const auto kind = static_cast<uint8_t>(packet[4]);
            ++traffic.packets_in;
            traffic.bytes_in += packet.size() + 28;
            heard = GetTickCount64();
            size_t at = 5;
            if (kind == P_ERROR) {
                const auto code = static_cast<uint8_t>(packet[5]);
                if (code == ERR_GONE && online) { online = false; hello_at = 0; continue; }
                if (code == ERR_RATE && !online) continue;
                failure = code >= ERR_TAKEN && code <= ERR_GONE ? static_cast<Error>(code) : code == 6 ? ERR_SERVER_FULL : code == 7 ? ERR_NICK : code == 8 ? ERR_NICK_TAKEN : ERR_WRONG;
                break;
            }
            uint32_t sid = 0;
            if (kind == P_PONG) {
                uint32_t sent = 0;
                if (take(packet, at, &sent)) {
                    const int rtt = static_cast<int>(static_cast<uint32_t>(GetTickCount64()) - sent);
                    {
                        std::lock_guard<std::mutex> guard(lock_);
                        status_.traffic.jitter = jitter_step(status_.traffic.jitter, status_.rtt, rtt);
                        status_.rtt = rtt;
                    }
                    if (online && !public_nick_.empty()) {  // потерялся пакет с ником - сервер без ника не держит
                        auto presence = header(0x07, session);
                        put(presence, static_cast<uint8_t>(member));
                        put(presence, static_cast<uint8_t>(public_nick_.size()));
                        raw(presence + public_nick_);
                    }
                    if (online) {  // пинг для списка игроков в лаунчере
                        auto report = header(0x13, session);
                        put(report, static_cast<uint8_t>(member));
                        put(report, static_cast<uint16_t>(std::clamp(rtt, 0, 9999)));
                        raw(report);
                        // Номер компьютера от лаунчера (хеш MAC-адреса), вместе с пингом: потерялся пакет - дойдёт следующий.
                        char hex[40]{};
                        if (GetEnvironmentVariableA("LEONIX_MACHINE_ID", hex, sizeof hex) == 32) {
                            auto ident = header(0x14, session);
                            put(ident, static_cast<uint8_t>(member));
                            for (int i = 0; i < 16; ++i) {
                                const char pair[3] = {hex[i * 2], hex[i * 2 + 1], 0};
                                put(ident, static_cast<uint8_t>(std::strtoul(pair, nullptr, 16)));
                            }
                            raw(ident);
                        }
                    }
                }
                continue;
            }
            if (!take(packet, at, &sid) || sid != session) continue;
            if (kind == P_WELCOME) {
                uint8_t id = 0;
                if (!take(packet, at, &id) || !id) continue;
                member = id;
                online = true;
                if (!public_nick_.empty()) {
                    auto presence = header(0x07, session);
                    put(presence, static_cast<uint8_t>(member));
                    put(presence, static_cast<uint8_t>(public_nick_.size()));
                    raw(presence + public_nick_);
                }
                std::lock_guard<std::mutex> guard(lock_);
                status_.state = State::Online;
                status_.member = member;
                status_.error = ERR_NONE;
            } else if (kind == P_ROSTER) {
                uint8_t host = 0, count = 0;
                if (!take(packet, at, &host) || !take(packet, at, &count) || at + count != packet.size()) continue;
                std::lock_guard<std::mutex> guard(lock_);
                status_.host = host;
                status_.members.assign(packet.begin() + static_cast<std::ptrdiff_t>(at), packet.end());
                for (auto& id : status_.members) id = static_cast<uint8_t>(id);
            } else if (kind == P_OWNER && online) {
                uint8_t count = 0;
                if (!take(packet, at, &count) || at + count * 7u != packet.size()) continue;
                std::lock_guard<std::mutex> guard(lock_);
                for (uint8_t i = 0; i < count && owners_.size() < 1024; ++i) {
                    OwnerNote note;
                    uint8_t owner = 0;
                    take(packet, at, &note.object);
                    take(packet, at, &owner);
                    take(packet, at, &note.epoch);
                    note.owner = owner;
                    owners_.push_back(note);
                }
            } else if (kind == P_TUNE && online) {
                // Настройки синхронизации от сервера: номер набора и пары (номер параметра, значение).
                uint32_t set = 0;
                uint8_t count = 0;
                if (!take(packet, at, &set) || !take(packet, at, &count) || at + count * 5u != packet.size()) continue;
                std::vector<std::pair<uint8_t, float>> values;
                for (uint8_t i = 0; i < count; ++i) {
                    uint8_t id = 0;
                    float value = 0;
                    take(packet, at, &id);
                    take(packet, at, &value);
                    values.emplace_back(id, value);
                }
                std::lock_guard<std::mutex> guard(lock_);
                tune_new_ = true;
                tune_set_ = set;
                tune_ = std::move(values);
            } else if ((kind == P_DATA || kind == P_NEAR) && online) {
                uint8_t from = 0;
                if (!take(packet, at, &from) || !from || from == member) continue;
                uint32_t their_epoch = 0;
                uint64_t their_counter = 0;
                std::string plain;
                if (!cipher.open(packet.substr(0, at), packet.substr(at), &their_epoch, &their_counter, &plain)) { ++traffic.dropped; continue; }
                auto& peer = kind == P_NEAR ? near_peers[from] : peers[from];
                // Повтор или старый пакет того же подключения отбрасывается; новое подключение (epoch) начинает счёт заново.
                if (peer.epoch == their_epoch && their_counter <= peer.counter) { ++traffic.dropped; continue; }
                // В потоке кадров движения большие пропуски — это сервер прореживает кадры дальнему игроку, не потери.
                const uint64_t gap = peer.epoch == their_epoch ? loss_gap(peer.counter, their_counter) : 0;
                if (kind == P_DATA || gap <= 3) traffic.lost += gap;
                peer = {their_epoch, their_counter};
                std::lock_guard<std::mutex> guard(lock_);
                if (incoming_.size() >= QUEUE_MAX) {
                    incoming_.pop_front();
                    ++status_.traffic.queue_drops;
                }
                incoming_.push_back({from, std::move(plain), steady_seconds()});
            }
        }
    }
    if (online) {
        auto packet = header(P_LEAVE, session);
        put(packet, static_cast<uint8_t>(member));
        raw(packet);
    }
    closesocket(sock);
    if (failure != ERR_NONE) finish(failure);
}

}

namespace tv::coop {

std::string route_text(uint64_t model, const std::vector<RoutePoint>& points)
{
    char line[256];
    std::snprintf(line, sizeof line, "LeoniXRoute 1 %llx\n", static_cast<unsigned long long>(model));
    std::string text = line;
    for (const auto& p : points) {
        std::snprintf(line, sizeof line, "%.4f %.3f %.3f %.3f %.2f %.2f %.2f\n", p.t, p.pos[0], p.pos[1], p.pos[2], p.rot[0], p.rot[1], p.rot[2]);
        text += line;
    }
    return text;
}

bool route_parse(const std::string& text, uint64_t* model, std::vector<RoutePoint>* points)
{
    unsigned long long car = 0;
    if (std::sscanf(text.c_str(), "LeoniXRoute 1 %llx", &car) != 1 || !car) return false;
    points->clear();
    for (size_t at = text.find('\n'); at != std::string::npos && at + 1 < text.size(); at = text.find('\n', at + 1)) {
        const auto line = text.substr(at + 1, text.find('\n', at + 1) - at - 1);
        RoutePoint p;
        if (std::sscanf(line.c_str(), "%lf %f %f %f %f %f %f", &p.t, &p.pos[0], &p.pos[1], &p.pos[2], &p.rot[0], &p.rot[1], &p.rot[2]) != 7) continue;
        bool good = std::isfinite(p.t) && (points->empty() || p.t > points->back().t);
        for (int i = 0; i < 3; ++i) good = good && std::isfinite(p.pos[i]) && std::isfinite(p.rot[i]);
        if (good) points->push_back(p);
    }
    *model = car;
    return points->size() >= 2;
}

RoutePoint route_at(const std::vector<RoutePoint>& points, double t, float velocity[3])
{
    size_t low = 0, high = points.size() - 1;
    while (high - low > 1) {
        const size_t middle = (low + high) / 2;
        (points[middle].t <= t ? low : high) = middle;
    }
    const RoutePoint& a = points[low];
    const RoutePoint& b = points[high];
    const double span = b.t - a.t;
    const float u = static_cast<float>(span > 0 ? (t - a.t) / span : 0);
    const float share = u < 0 ? 0.f : u > 1 ? 1.f : u;
    RoutePoint out;
    out.t = t;
    for (int i = 0; i < 3; ++i) {
        out.pos[i] = a.pos[i] + (b.pos[i] - a.pos[i]) * share;
        // Угол — по короткой стороне: от 179° до -179° это 2°, а не 358°.
        float turn = std::fmod(b.rot[i] - a.rot[i], 360.f);
        if (turn > 180.f) turn -= 360.f;
        if (turn < -180.f) turn += 360.f;
        out.rot[i] = a.rot[i] + turn * share;
        velocity[i] = span > 0 ? static_cast<float>((b.pos[i] - a.pos[i]) / span) : 0.f;
    }
    return out;
}

}  // namespace tv::coop
