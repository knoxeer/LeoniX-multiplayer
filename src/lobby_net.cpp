// project: TheVild
#include <winsock2.h>
#include <ws2tcpip.h>
#include "parts.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <utility>

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "bcrypt.lib")

namespace tv::coop {
namespace {
constexpr ULONGLONG RENEW_MS = 30000, RETRY_MS = 3000, LOST_MS = 80000;
constexpr size_t LINES_MAX = 512, VOICE_MAX = 96;
}  // namespace

void Lobby::start(const std::string& server, bool voice)
{
    {
        std::lock_guard<std::mutex> guard(lock_);
        if (thread_.joinable() && server == server_) {
            if (voice != voice_) {
                voice_ = voice;
                wake_.notify_all();  // сразу сообщить серверу, слушаем ли голос
            }
            return;
        }
    }
    stop();
    std::lock_guard<std::mutex> guard(lock_);
    server_ = server;
    voice_ = voice;
    quit_ = false;
    std::memset(cookie_, 0, sizeof cookie_);
    BCryptGenRandom(nullptr, id_, sizeof id_, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    id_[0] |= 1;
    state_ = LobbyState::Connecting;
    thread_ = std::thread(&Lobby::run, this);
}

void Lobby::stop()
{
    {
        std::lock_guard<std::mutex> guard(lock_);
        quit_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
    state_ = LobbyState::Off;
}

bool Lobby::say(const std::string& nick, const std::string& text)
{
    std::lock_guard<std::mutex> guard(lock_);
    const auto sock = static_cast<SOCKET>(socket_.load());
    if (state_ != LobbyState::Online || sock == INVALID_SOCKET) return false;
    const auto packet = encode_say(id_, cookie_, nick, text);
    return ::send(sock, packet.data(), static_cast<int>(packet.size()), 0) == static_cast<int>(packet.size());
}

void Lobby::send_voice(uint16_t seq, const std::string& nick, const std::string& frame)
{
    std::lock_guard<std::mutex> guard(lock_);
    const auto sock = static_cast<SOCKET>(socket_.load());
    if (state_ != LobbyState::Online || !voice_ || sock == INVALID_SOCKET || frame.empty() || frame.size() > 400) return;
    const auto packet = encode_voice(id_, cookie_, seq, nick, frame);
    ::send(sock, packet.data(), static_cast<int>(packet.size()), 0);
}

bool Lobby::report_kill(const std::string& killer, const std::string& victim, uint32_t weapon)
{
    std::lock_guard<std::mutex> guard(lock_);
    const auto sock = static_cast<SOCKET>(socket_.load());
    if (state_ != LobbyState::Online || sock == INVALID_SOCKET || victim.empty()) return false;
    const auto packet = encode_kill_report(id_, cookie_, killer, victim, weapon);
    return ::send(sock, packet.data(), static_cast<int>(packet.size()), 0) == static_cast<int>(packet.size());
}

std::vector<LobbyKill> Lobby::take_kills()
{
    std::lock_guard<std::mutex> guard(lock_);
    std::vector<LobbyKill> out(kills_.begin(), kills_.end());
    kills_.clear();
    return out;
}

bool Lobby::request_history(uint32_t before)
{
    std::lock_guard<std::mutex> guard(lock_);
    const auto sock = static_cast<SOCKET>(socket_.load());
    if (state_ != LobbyState::Online || sock == INVALID_SOCKET) return false;
    const auto packet = encode_history(id_, cookie_, before, 50);
    return ::send(sock, packet.data(), static_cast<int>(packet.size()), 0) == static_cast<int>(packet.size());
}

std::vector<LobbyLine> Lobby::take_lines()
{
    std::lock_guard<std::mutex> guard(lock_);
    std::vector<LobbyLine> out(lines_.begin(), lines_.end());
    lines_.clear();
    return out;
}

std::vector<VoicePacket> Lobby::take_voice()
{
    std::lock_guard<std::mutex> guard(lock_);
    std::vector<VoicePacket> out(std::make_move_iterator(voice_in_.begin()), std::make_move_iterator(voice_in_.end()));
    voice_in_.clear();
    return out;
}

int Lobby::take_denied()
{
    std::lock_guard<std::mutex> guard(lock_);
    return std::exchange(denied_, 0);
}

// Под lock_.
void Lobby::deliver(const std::string& packet)
{
    LobbyLine line;
    if (decode_line(packet, &line.seq, &line.time, &line.nick, &line.text)) {
        if (!seen_.insert(line.seq).second) return;
        if (line.seq > last_) last_ = line.seq;
        lines_.push_back(std::move(line));
        if (lines_.size() > LINES_MAX) lines_.pop_front();
        return;
    }
    LobbyKill kill;
    if (decode_killed(packet, &kill.seq, &kill.time, &kill.killer, &kill.victim, &kill.weapon)) {
        if (!kills_seen_.insert(kill.seq).second) return;  // повтор последних убийств после переподписки
        kills_.push_back(std::move(kill));
        if (kills_.size() > 64) kills_.pop_front();
        return;
    }
    VoicePacket voice;
    if (voice_ && decode_voice(packet, &voice.speaker, &voice.seq, &voice.nick, &voice.frame)) {
        voice_in_.push_back(std::move(voice));
        if (voice_in_.size() > VOICE_MAX) voice_in_.pop_front();
        return;
    }
    uint32_t first = 0, last = 0;
    if (decode_range(packet, &first, &last)) {
        first_ = first;
        if (last > last_) last_ = last;
        return;
    }
    int what = 0;
    if (decode_denied(packet, &what)) denied_ = what;
}

void Lobby::run()
{
    std::string host;
    uint16_t port = DEFAULT_PORT;
    std::unique_lock<std::mutex> lock(lock_);
    if (!parse_server(server_, &host, &port)) {
        state_ = LobbyState::Off;
        return;
    }
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        state_ = LobbyState::Off;
        return;
    }
    SOCKET sock = INVALID_SOCKET;
    ULONGLONG next_listen = 0, heard = GetTickCount64();
    bool sent_voice = voice_;
    while (!quit_) {
        const ULONGLONG now = GetTickCount64();
        if (sock == INVALID_SOCKET) {
            lock.unlock();
            addrinfo hints{}, *found = nullptr;
            hints.ai_family = AF_INET;
            hints.ai_socktype = SOCK_DGRAM;
            hints.ai_protocol = IPPROTO_UDP;
            SOCKET fresh = INVALID_SOCKET;
            if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &found) == 0 && found) {
                fresh = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
                if (fresh != INVALID_SOCKET && connect(fresh, found->ai_addr, static_cast<int>(found->ai_addrlen)) != 0) {
                    closesocket(fresh);
                    fresh = INVALID_SOCKET;
                }
                freeaddrinfo(found);
            }
            lock.lock();
            if (fresh == INVALID_SOCKET) {
                wake_.wait_for(lock, std::chrono::seconds(10), [&] { return quit_; });
                continue;
            }
            sock = fresh;
            socket_ = static_cast<uintptr_t>(sock);
            next_listen = 0;
            heard = now;
        }
        if (now >= next_listen || sent_voice != voice_) {
            sent_voice = voice_;
            const auto packet = encode_listen(id_, cookie_, voice_);
            ::send(sock, packet.data(), static_cast<int>(packet.size()), 0);
            next_listen = now + (state_ == LobbyState::Online ? RENEW_MS : RETRY_MS);
        }
        if (state_ == LobbyState::Online && now - heard > LOST_MS) state_ = LobbyState::Connecting;
        lock.unlock();
        fd_set readable;
        FD_ZERO(&readable);
        FD_SET(sock, &readable);
        timeval wait{0, 200000};
        const int ready = select(0, &readable, nullptr, nullptr, &wait);
        char buffer[1500];
        const int got = ready > 0 ? recv(sock, buffer, sizeof buffer, 0) : 0;
        lock.lock();
        if (got <= 0) continue;  // ICMP «порт закрыт» тоже сюда: просто повторим подписку позже
        const std::string packet(buffer, static_cast<size_t>(got));
        uint8_t cookie[4];
        bool listening = false;
        if (decode_hello(packet, cookie, &listening)) {
            heard = GetTickCount64();
            const bool fresh_cookie = std::memcmp(cookie, cookie_, 4) != 0;
            std::memcpy(cookie_, cookie, 4);
            state_ = listening ? LobbyState::Online : LobbyState::Connecting;
            // Первый ответ (или сервер перезапущен): сразу подписаться с новым cookie.
            if (!listening && fresh_cookie) next_listen = 0;
            else if (listening) next_listen = heard + RENEW_MS;
            continue;
        }
        heard = GetTickCount64();
        deliver(packet);
    }
    socket_ = ~uintptr_t(0);
    if (sock != INVALID_SOCKET) closesocket(sock);
    WSACleanup();
}

}  // namespace tv::coop
