/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "MojoDevice.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <thread>

#include <fcntl.h>
#include <linux/hidraw.h>
#include <poll.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <unistd.h>

using namespace std::chrono_literals;

static std::string ReadFile(const std::string& name)
{
    std::string result;
    int file = open(name.c_str(), O_RDONLY | O_CLOEXEC);
    if(file < 0) return result;
    char buf[4096];
    ssize_t n;
    while((n = read(file, buf, sizeof(buf))) > 0) result.append(buf, (size_t)n);
    close(file);
    return result;
}

/* Looks for a top-level collection with usage ff01:ff01. */
static bool HasConfigCollection(const std::string& d)
{
    uint32_t page = 0, usage = 0;
    int      depth = 0;
    for(size_t i = 0; i < d.size();)
    {
        const uint8_t item = (uint8_t)d[i++];
        if(item == 0xFE) { if(i >= d.size()) break; i += 2 + (uint8_t)d[i]; continue; }
        const size_t size = (item & 3) == 3 ? 4 : (item & 3);
        if(i + size > d.size()) break;
        uint32_t value = 0;
        for(size_t k = 0; k < size; k++) value |= (uint32_t)(uint8_t)d[i + k] << (8 * k);
        i += size;
        switch(item & 0xFC)
        {
            case 0x04: page  = value; break;
            case 0x08: usage = size == 4 ? value : (page << 16 | value); break;
            case 0xA0: if(depth++ == 0 && usage == 0xFF01FF01) return true; usage = 0; break;
            case 0xC0: depth--; usage = 0; break;
            case 0x80: case 0x90: case 0xB0: usage = 0; break;
        }
    }
    return false;
}

MojoDevice::MojoDevice()
{
    int found = 0;
    std::string others;

    for(int i = 0; i < 64; i++)
    {
        const std::string node = "hidraw" + std::to_string(i);
        const std::string dev  = "/sys/class/hidraw/" + node + "/device/";
        if(ReadFile(dev + "uevent").find("HID_ID=0003:0000260D:00001027") == std::string::npos) continue;
        const std::string descriptor = ReadFile(dev + "report_descriptor");
        if(!HasConfigCollection(descriptor))
        {
            char hex[4];
            others += " " + node + ":";
            for(size_t k = 0; k < descriptor.size() && k < 12; k++)
            {
                snprintf(hex, sizeof(hex), "%02x", (uint8_t)descriptor[k]);
                others += hex;
            }
            continue;
        }
        path    = "/dev/" + node;
        version = ReadFile(dev + "../../bcdDevice");
        version.erase(std::remove_if(version.begin(), version.end(), ::isspace), version.end());
        found++;
    }
    if(found == 0 && !others.empty())
        throw MojoError("Mouse found, but without a matching configuration interface (" + others.substr(1) + ").");
    if(found == 0) throw MojoError("No MOJO MJ-189 (260d:1027) found.");
    if(found > 1)  throw MojoError("Several matching mice found, please connect only one.");

    fd = open(path.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if(fd < 0)
    {
        if(errno == EACCES || errno == EPERM)
            throw MojoError("No access to " + path + ". Please install the udev rule and reconnect the mouse.");
        throw MojoError("Cannot open the mouse: " + std::string(strerror(errno)));
    }
    flock(fd, LOCK_EX);
}

MojoDevice::~MojoDevice()
{
    if(fd >= 0) close(fd);
}

/* hidraw expects a leading report number (0). */
void MojoDevice::Command(uint8_t opcode, uint8_t a, uint8_t b)
{
    uint8_t buf[9] = { 0, opcode, a, b, 0, 0, 0, 0, 0 };
    uint8_t sum = 0;
    for(int i = 1; i < 8; i++) sum += buf[i];
    buf[8] = (uint8_t)~sum;
    if(ioctl(fd, HIDIOCSFEATURE(9), buf) < 0)
        throw MojoError("Command failed: " + std::string(strerror(errno)));
    std::this_thread::sleep_for(15ms);
}

std::array<uint8_t, 8> MojoDevice::Reply(uint8_t opcode)
{
    uint8_t buf[9] = {};
    int n = ioctl(fd, HIDIOCGFEATURE(9), buf);
    if(n != 9 || buf[1] != opcode)
        throw MojoError("Unexpected reply from the mouse.");
    std::array<uint8_t, 8> result;
    memcpy(result.data(), buf + 1, 8);
    return result;
}

template<typename F> static auto Retry(F read_once) -> decltype(read_once())
{
    for(int attempt = 1; ; attempt++)
    {
        try { return read_once(); }
        catch(const MojoError&)
        {
            if(attempt >= 4) throw;
            std::this_thread::sleep_for(std::chrono::milliseconds(60 * attempt));
        }
    }
}

uint8_t MojoDevice::ActiveProfile()
{
    return Retry([this] { return ActiveProfileOnce(); });
}

MojoProfile MojoDevice::ReadProfile(uint8_t number)
{
    return Retry([this, number] { return ReadProfileOnce(number); });
}

uint8_t MojoDevice::ActiveProfileOnce()
{
    Command(0x84);
    uint8_t number = Reply(0x84)[1];
    if(number > 5) throw MojoError("Active mouse profile not recognized.");
    return number;
}

MojoProfile MojoDevice::ReadProfileOnce(uint8_t number)
{
    MojoProfile data;
    uint8_t     packet[65];
    pollfd      p = { fd, POLLIN, 0 };

    std::this_thread::sleep_for(30ms);
    while(poll(&p, 1, 0) > 0 && (p.revents & POLLIN))
        if(read(fd, packet, sizeof(packet)) <= 0) break;

    Command(0x86, number);
    auto head = Reply(0x86);
    if(head[1] != number || head[2] != 128) throw MojoError("This firmware uses an unknown profile format.");

    for(int part = 0; part < 2; part++)
    {
        p.revents = 0;
        if(poll(&p, 1, 1000) <= 0 || read(fd, packet, sizeof(packet)) != 64)
            throw MojoError("Could not read the complete mouse profile.");
        memcpy(data.data() + part * 64, packet, 64);
    }
    return data;
}

/* Sends 128 bytes as two reports. */
void MojoDevice::SendPackets(const uint8_t* data)
{
    for(int part = 0; part < 2; part++)
    {
        uint8_t packet[65] = {};
        memcpy(packet + 1, data + part * 64, 64);
        if(write(fd, packet, sizeof(packet)) != (ssize_t)sizeof(packet))
            throw MojoError("Could not send data to the mouse.");
        std::this_thread::sleep_for(16ms);
    }
}

void MojoDevice::SendProfile(uint8_t number, const MojoProfile& data)
{
    Command(0x06, number, 128);
    std::this_thread::sleep_for(64ms);
    SendPackets(data.data());
    std::this_thread::sleep_for(120ms);
}

void MojoDevice::SetDisplay(int mode, const MojoImage& image)
{
    if(mode == MOJO_DISPLAY_CUSTOM)
    {
        for(int page = 0; page < 4; page++)
        {
            Command(0x09, (uint8_t)page, 128);
            std::this_thread::sleep_for(64ms);
            SendPackets(image.data() + page * 128);
            std::this_thread::sleep_for(80ms);
        }
    }
    Command(0x0A, (uint8_t)mode);
    std::this_thread::sleep_for(80ms);
}

/* One line per profile: "<number> <256 hex digits>" */
static std::map<int, std::string> LoadBackup(const std::string& file)
{
    std::map<int, std::string> result;
    std::ifstream in(file);
    int number;
    std::string hex;
    while(in >> number >> hex) result[number] = hex;
    return result;
}

static void Backup(const std::string& file, uint8_t number, const MojoProfile& data)
{
    auto all = LoadBackup(file);
    if(all.count(number)) return;
    std::string hex;
    char tmp[3];
    for(uint8_t b : data) { snprintf(tmp, sizeof(tmp), "%02x", b); hex += tmp; }
    all[number] = hex;
    {
        std::ofstream out(file + ".tmp", std::ios::trunc);
        for(auto& entry : all) out << entry.first << ' ' << entry.second << '\n';
        out.flush();
        if(!out) throw MojoError("Could not save the backup, nothing was changed.");
    }
    if(rename((file + ".tmp").c_str(), file.c_str()) != 0)
        throw MojoError("Could not save the backup, nothing was changed.");
}

bool MojoDevice::SetLights(const std::optional<MojoBody>& body, const std::optional<MojoWheel>& wheel,
                           const std::string& backup_file)
{
    const uint8_t     number = ActiveProfile();
    const MojoProfile before = ReadProfile(number);
    MojoProfile       after  = before;

    if(body)  std::copy(body->begin(),  body->end(),  after.begin() + MOJO_BODY_OFFSET);
    if(wheel) std::copy(wheel->begin(), wheel->end(), after.begin() + MOJO_WHEEL_OFFSET);
    if(after == before) return false;

    /* Read twice so a read error is never written back. */
    if(ReadProfile(number) != before || before[71] == 0)
        throw MojoError("Mouse profile could not be read reliably, nothing was changed.");
    Backup(backup_file, number, before);
    if(ActiveProfile() != number)
        throw MojoError("The mouse profile was switched, nothing was changed.");

    try
    {
        SendProfile(number, after);
        for(int check = 0; check < 3; check++)
        {
            if(ReadProfile(number) == after) return true;
            std::this_thread::sleep_for(100ms);
        }
    }
    catch(const MojoError&) {}

    bool restored = false;
    for(int attempt = 0; attempt < 3 && !restored; attempt++)
    {
        std::this_thread::sleep_for(150ms);
        try
        {
            if(ReadProfile(number) != before) SendProfile(number, before);
            restored = ReadProfile(number) == before;
        }
        catch(const MojoError&) {}
    }
    throw MojoError(restored
        ? "The mouse did not confirm the change, the previous state was restored."
        : "The mouse did not confirm the change. Please reconnect it. Backup: " + backup_file);
}

void MojoDevice::Restore(const std::string& backup_file)
{
    auto all   = LoadBackup(backup_file);
    auto entry = all.find(ActiveProfile());
    if(entry == all.end()) throw MojoError("No backup exists for this mouse profile yet.");
    if(entry->second.size() != 256 || entry->second.find_first_not_of("0123456789abcdef") != std::string::npos)
        throw MojoError("The backup is damaged.");
    MojoProfile data;
    for(size_t i = 0; i < 128; i++) data[i] = (uint8_t)std::stoi(entry->second.substr(i * 2, 2), nullptr, 16);
    MojoBody  body;
    MojoWheel wheel;
    std::copy_n(data.begin() + MOJO_BODY_OFFSET,  6,  body.begin());
    std::copy_n(data.begin() + MOJO_WHEEL_OFFSET, 24, wheel.begin());
    SetLights(body, wheel, backup_file);
}
