#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>
#include <sstream>

extern "C" {
#include "protocol.h"
}

class Serial {
    HANDLE port = INVALID_HANDLE_VALUE;
    uint8_t next_id = 0;
    FrameParser parser{};
    uint8_t incoming[256]{};
    DWORD next_byte = 0, byte_count = 0;
    uint32_t sequence = 0, first_tick = 0, last_tick = 0;
    uint32_t first_sequence = 0, first_device_tick = 0, last_device_tick = 0;
    uint32_t received = 0, missed = 0, parse_errors = 0;
    bool live = false;

    void sample(const Message &message)
    {
        if (!live) return;
        if (message.id != 0 || message.length != STREAM_PAYLOAD_BYTES) {
            ++parse_errors;
            return;
        }
        const auto *p = message.payload;
        uint32_t seq = Wire_Get32(p);
        if (received) {
            uint32_t delta = seq - sequence;
            if (delta == 0) return;
            if (delta < 0x80000000UL) missed += delta - 1U;
            else { // MCU reset while the serial connection stayed open.
                received = missed = 0;
                std::cout << "RESET\n";
            }
        }
        sequence = seq;
        last_tick = GetTickCount();
        last_device_tick = Wire_Get32(p + 4);
        if (++received == 1) {
            first_tick = last_tick;
            first_sequence = sequence;
            first_device_tick = last_device_tick;
        }

        std::cout << "T," << seq << ',' << Wire_Get32(p+4);
        for (unsigned i = 0; i < 6; ++i)
            std::cout << ',' << static_cast<int16_t>(Wire_Get16(p+8+2*i));
        std::cout << ',' << Wire_Get32(p+20);
        for (unsigned i = 0; i < 5; ++i) std::cout << ',' << Wire_Get16(p+24+2*i);
        std::cout << ',' << unsigned(p[34]) << ',' << unsigned(p[35]) << '\n' << std::flush;
    }

public:
    explicit Serial(const std::string &name)
    {
        std::string path = "\\\\.\\" + name;
        port = CreateFileA(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                           OPEN_EXISTING, 0, nullptr);
        if (port == INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot open " + name);

        DCB dcb{};
        dcb.DCBlength = sizeof(dcb);
        if (!GetCommState(port, &dcb)) fail_config();
        dcb.BaudRate = CBR_115200;
        dcb.ByteSize = 8;
        dcb.Parity = NOPARITY;
        dcb.StopBits = ONESTOPBIT;
        dcb.fBinary = TRUE;
        dcb.fParity = dcb.fOutxCtsFlow = dcb.fOutxDsrFlow = dcb.fDsrSensitivity = FALSE;
        dcb.fOutX = dcb.fInX = dcb.fAbortOnError = FALSE;
        dcb.fDtrControl = DTR_CONTROL_DISABLE;
        dcb.fRtsControl = RTS_CONTROL_DISABLE;
        COMMTIMEOUTS timeouts{};
        timeouts.ReadIntervalTimeout = MAXDWORD;
        timeouts.ReadTotalTimeoutMultiplier = MAXDWORD;
        timeouts.ReadTotalTimeoutConstant = 20;
        timeouts.WriteTotalTimeoutConstant = 200;
        if (!SetCommState(port, &dcb) || !SetCommTimeouts(port, &timeouts)) fail_config();
    }

    Serial(const Serial &) = delete;
    Serial &operator=(const Serial &) = delete;
    ~Serial() { CloseHandle(port); }

    [[noreturn]] void fail_config()
    {
        CloseHandle(port);
        throw std::runtime_error("Cannot configure serial port");
    }

    bool pump(Message &reply)
    {
        if (next_byte == byte_count) {
            next_byte = 0;
            if (!ReadFile(port, incoming, sizeof(incoming), &byte_count, nullptr))
                throw std::runtime_error("Serial read failed");
        }
        while (next_byte < byte_count) {
            int parsed = Protocol_Feed(&parser, incoming[next_byte++], GetTickCount(), &reply);
            if (parsed < 0) ++parse_errors;
            if (parsed > 0) {
                if (reply.command == STREAM_FRAME) sample(reply);
                else return true;
            }
        }
        return false;
    }

    void capture(bool enabled)
    {
        if (enabled && !live) received = missed = parse_errors = 0;
        live = enabled;
    }

    void link_stats() const
    {
        uint32_t elapsed = last_tick - first_tick;
        double rate = received > 1 && elapsed ? (received - 1) * 1000.0 / elapsed : 0;
        uint32_t device_elapsed = last_device_tick - first_device_tick;
        double device_rate = received > 1 && device_elapsed
                                 ? (sequence - first_sequence) * 1000.0 / device_elapsed : 0;
        std::cout << "stream_received=" << received << " stream_missing=" << missed
                  << " host_parse_errors=" << parse_errors << " receive_hz=" << rate
                  << " device_sample_hz=" << device_rate << '\n';
    }

    Message request(Message message)
    {
        uint8_t bytes[PROTOCOL_MAX_FRAME];
        DWORD count;
        Message reply{};
        for (unsigned attempt = 0; attempt < 3; ++attempt) {
            message.id = ++next_id;
            unsigned length = Protocol_Encode(&message, bytes);
            if (!WriteFile(port, bytes, length, &count, nullptr) || count != length)
                throw std::runtime_error("Serial write failed");

            const auto start = GetTickCount();
            while (GetTickCount() - start < 1400U) {
                if (pump(reply) && reply.id == message.id &&
                    reply.command == (message.command | 0x80U))
                    return reply;
            }
        }
        throw std::runtime_error("No matching reply before timeout");
    }
};

static void require(const Message &reply, unsigned length)
{
    if (reply.length == 0 || reply.payload[0] != REPLY_OK || reply.length != length) {
        if (reply.length && reply.payload[0] != REPLY_OK)
            throw std::runtime_error("Device error " + std::to_string(reply.payload[0]));
        throw std::runtime_error("Unexpected response length");
    }
}

static Message request(Serial &port, uint8_t command)
{
    Message message{};
    message.command = command;
    return port.request(message);
}

static void status(const Message &reply)
{
    require(reply, 26);
    const auto *p = reply.payload;
    std::cout << "samples=" << Wire_Get32(p+1) << " temp_raw=" << Wire_Get16(p+5)
              << " light_raw=" << Wire_Get16(p+7) << " pot=" << Wire_Get16(p+9)
              << " threshold=" << Wire_Get16(p+11) << " alarm=" << unsigned(p[13])
              << " flash_ready=" << unsigned(p[14]) << " write_enabled=" << unsigned(p[15])
              << " selftest=" << unsigned(p[16]) << " valid=" << unsigned(p[17])
              << " invalid=" << unsigned(p[18]) << " unknown=" << unsigned(p[19])
              << " slots=" << unsigned(p[20]) << " event_samples=" << Wire_Get16(p+21)
              << " jedec=" << std::hex << std::setfill('0') << std::setw(2) << unsigned(p[23])
              << ' ' << std::setw(2) << unsigned(p[24]) << ' ' << std::setw(2) << unsigned(p[25])
              << std::dec << '\n';
}

static void stats(const Message &reply)
{
    require(reply, reply.length == 46 ? 46 : 59);
    const auto *p = reply.payload;
    const char *counters[] = {"sample_errors", "overruns", "dropped", "saved",
                              "storage_errors", "uart_errors", "frame_errors"};
    const char *resources[] = {"heap_min_bytes", "sensor_stack_words", "storage_stack_words",
                               "ui_stack_words", "i2c_wait_ms"};
    for (unsigned i = 0; i < 7; ++i) std::cout << counters[i] << '=' << Wire_Get32(p+1+4*i) << '\n';
    for (unsigned i = 0; i < 5; ++i) std::cout << resources[i] << '=' << Wire_Get16(p+29+2*i) << '\n';
    std::cout << "oled_errors=" << unsigned(p[39]) << "\noled_hold_ms=" << Wire_Get16(p+40)
              << "\nsample_min_ms=" << Wire_Get16(p+42)
              << "\nsample_max_ms=" << Wire_Get16(p+44) << '\n';
    if (reply.length == 59)
        std::cout << "write_denied=" << Wire_Get32(p+46)
                  << "\nstorage_unavailable=" << Wire_Get32(p+50)
                  << "\nstorage_io_errors=" << Wire_Get32(p+54)
                  << "\nlast_storage_result=" << unsigned(p[58]) << '\n';
}

static void health(const Message &reply)
{
    require(reply, reply.length == 43 ? 43 : 51);
    const auto *p = reply.payload;
    const auto reset = Wire_Get32(p + 1);
    std::cout << "reset_flags=0x" << std::hex << reset << std::dec
              << "\niwdg_reset=" << ((reset >> 29) & 1U)
              << "\nhealthy=" << unsigned(p[5])
              << "\nsample_ready=" << unsigned(p[6]) << '\n';
    if (p[6]) {
        const char *names[] = {"ax", "ay", "az", "gx", "gy", "gz"};
        std::cout << "sample_source=sensor sample_time_ms=" << Wire_Get32(p+7);
        for (unsigned axis = 0; axis < 6; ++axis)
            std::cout << ' ' << names[axis] << '='
                      << static_cast<int16_t>(Wire_Get16(p+11+2*axis));
        std::cout << '\n';
    }
    std::cout << "adc_errors=" << Wire_Get32(p+23)
              << "\ni2c_errors=" << Wire_Get32(p+27)
              << "\ni2c_recoveries=" << Wire_Get32(p+31)
              << "\nrx_overflows=" << Wire_Get32(p+35)
              << "\nsample_age_ms=" << Wire_Get32(p+39) << '\n';
    if (reply.length == 51)
        std::cout << "storage_queue_drops=" << Wire_Get32(p+43)
                  << "\nstorage_verify_errors=" << Wire_Get32(p+47) << '\n';
}

static void list(Serial &port, unsigned slots)
{
    Message message{};
    message.command = CMD_LIST;
    message.length = 1;
    std::cout << "slot sequence trigger_ms source\n";
    for (unsigned slot = 0; slot < slots; ++slot) {
        message.payload[0] = static_cast<uint8_t>(slot);
        auto reply = port.request(message);
        if (reply.length == 1 && reply.payload[0] == REPLY_MISSING) continue;
        require(reply, reply.length == 9 ? 9 : 10);
        std::cout << slot << ' ' << Wire_Get32(reply.payload+1) << ' '
                  << Wire_Get32(reply.payload+5) << ' '
                  << (reply.length == 9 ? "legacy" : reply.payload[9] ? "synthetic" : "sensor") << '\n';
    }
}

static void read_event(Serial &port, uint32_t sequence, uint16_t samples, bool csv)
{
    Message message{};
    message.command = CMD_READ;
    message.length = 6;
    Wire_Put32(message.payload, sequence);
    if (csv) std::cout << "time_ms,ax,ay,az,gx,gy,gz\n";
    for (uint16_t i = 0; i < samples; ++i) {
        Wire_Put16(message.payload+4, i);
        auto reply = port.request(message);
        require(reply, 17);
        std::cout << Wire_Get32(reply.payload+1);
        for (unsigned j = 0; j < 6; ++j)
            std::cout << (csv ? ',' : ' ') << static_cast<int16_t>(Wire_Get16(reply.payload+5+2*j));
        std::cout << '\n';
    }
}

static void stream_info(Serial &port, bool print)
{
    auto reply = request(port, CMD_STREAM_INFO);
    require(reply, 16);
    if (!print) return;
    const auto *p = reply.payload;
    std::cout << "stream_enabled=" << unsigned(p[1])
              << " stream_device_drops=" << Wire_Get32(p+2)
              << " sample_period_ms=" << Wire_Get16(p+6)
              << " flash_capacity_bytes=" << Wire_Get32(p+8)
              << " accel_lsb_per_g=" << Wire_Get16(p+12)
              << " gyro_lsb_per_dps=" << Wire_Get16(p+14) << '\n';
    port.link_stats();
}

static void set_stream(Serial &port, bool enabled)
{
    Message message{};
    message.command = CMD_STREAM;
    message.length = 1;
    message.payload[0] = enabled;
    require(port.request(message), 1);
    port.capture(enabled);
}

static Message verify_event(Serial &port, uint32_t sequence)
{
    Message message{};
    message.command = CMD_VERIFY;
    message.length = 4;
    Wire_Put32(message.payload, sequence);
    auto reply = port.request(message);
    require(reply, 5);
    return reply;
}

static void user_status(Serial &port)
{
    auto reply = request(port, CMD_USER_STATUS);
    if (reply.length == 1 && reply.payload[0] == REPLY_INVALID) return;
    require(reply, 20);
    const auto *p = reply.payload;
    std::cout << "uptime_ms=" << Wire_Get32(p+1)
              << " sensor_state=" << unsigned(p[5])
              << " record_activity=" << unsigned(p[6])
              << " record_result=" << unsigned(p[7])
              << " record_error=" << unsigned(p[8])
              << " adc_valid=" << unsigned(p[9])
              << " sample_gaps=" << Wire_Get32(p+10)
              << " max_sample_gap_ms=" << Wire_Get32(p+14)
              << " record_enabled=" << unsigned(p[18])
              << " mode_streaming=" << unsigned(p[19]) << '\n';
}

static void record_mode(Serial &port, bool enabled)
{
    Message message{};
    message.command = CMD_RECORD;
    message.length = 1;
    message.payload[0] = enabled;
    require(port.request(message), 1);
}

static int service(Serial &port)
{
    HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    if (GetFileType(input) != FILE_TYPE_PIPE)
        throw std::runtime_error("service expects piped stdin");
    std::string pending;
    Message reply{};
    bool enabled = false;
    DWORD last_request = GetTickCount();
    std::cout << "READY\n" << std::flush;
    for (;;) {
        DWORD available;
        if (!PeekNamedPipe(input, nullptr, 0, nullptr, &available, nullptr)) break;
        if (available) {
            char bytes[128];
            DWORD count;
            if (!ReadFile(input, bytes, available > sizeof(bytes) ? sizeof(bytes) : available,
                          &count, nullptr) || count == 0) break;
            pending.append(bytes, count);
            if (pending.size() > 512) throw std::runtime_error("Service command too long");
        }
        auto newline = pending.find('\n');
        if (newline != std::string::npos) {
            std::istringstream input_line(pending.substr(0, newline));
            pending.erase(0, newline + 1);
            std::string verb;
            uint32_t token, seq;
            if (!(input_line >> token >> verb))
                throw std::runtime_error("Invalid service command");
            std::cout << "BEGIN " << token << '\n' << std::flush;
            try {
                if (verb == "start" || verb == "stop" || verb == "quit") {
                    set_stream(port, verb == "start");
                    enabled = verb == "start";
                } else if (verb == "snapshot") {
                    status(request(port, CMD_STATUS));
                    stats(request(port, CMD_STATS));
                    health(request(port, CMD_HEALTH));
                    stream_info(port, true);
                    user_status(port);
                } else if (verb == "record-arm" || verb == "record-stop") {
                    record_mode(port, verb == "record-arm");
                    user_status(port);
                } else if (verb == "test-event") {
                    Message injection{};
                    injection.command = CMD_TEST_EVENT;
                    injection.length = 4;
                    Wire_Put32(injection.payload, 0x53594E31UL);
                    require(port.request(injection), 1);
                } else if (verb == "link") {
                    stream_info(port, true);
                } else if (verb == "list") {
                    auto device = request(port, CMD_STATUS);
                    require(device, 26);
                    list(port, device.payload[20]);
                } else if (verb == "event" && (input_line >> seq)) {
                    auto verified = verify_event(port, seq);
                    auto count = Wire_Get16(verified.payload+1);
                    auto pre = Wire_Get16(verified.payload+3);
                    std::cout << "VERIFIED " << count << ' ' << pre << '\n';
                    read_event(port, seq, count, true);
                    verify_event(port, seq);
                } else {
                    throw std::runtime_error("Unknown service command");
                }
                std::cout << "END " << token << " OK\n" << std::flush;
                if (verb == "quit") return 0;
            } catch (const std::exception &error) {
                std::cout << "END " << token << " ERROR " << error.what() << '\n' << std::flush;
                if (verb == "quit") return 1;
            }
            last_request = GetTickCount();
        } else if (enabled && GetTickCount() - last_request >= 2000) {
            stream_info(port, false);
            last_request = GetTickCount();
        } else {
            port.pump(reply);
        }
    }
    if (enabled) set_stream(port, false);
    return 0;
}

int main(int argc, char *argv[])
{
    constexpr auto usage = "Usage: edm COM3 status|stats|debug|health|snapshot|list|service|read SEQUENCE|export SEQUENCE\n";
    if (argc == 2 && std::string(argv[1]) == "--help") {
        std::cout << usage;
        return 0;
    }
    try {
        if (argc < 3) throw std::runtime_error(usage);
        std::string command = argv[2];
        bool reading = command == "read" || command == "export";
        if ((command != "status" && command != "stats" && command != "debug" && command != "health" && command != "snapshot" && command != "list" && command != "service" && !reading) ||
            argc != (reading ? 4 : 3)) throw std::runtime_error(usage);
        uint32_t sequence = 0;
        if (reading) {
            std::string number = argv[3];
            if (number.find_first_not_of("0123456789") != std::string::npos || number.empty())
                throw std::runtime_error("Invalid event sequence");
            auto value = std::stoull(number);
            if (value > UINT32_MAX) throw std::runtime_error("Invalid event sequence");
            sequence = static_cast<uint32_t>(value);
        }
        Serial port(argv[1]);
        if (command == "service") return service(port);
        if (command == "stats") {
            stats(request(port, CMD_STATS));
        } else if (command == "health") {
            health(request(port, CMD_HEALTH));
        } else if (command == "snapshot") {
            status(request(port, CMD_STATUS));
            stats(request(port, CMD_STATS));
            health(request(port, CMD_HEALTH));
            user_status(port);
        } else if (command == "debug") {
            auto reply = request(port, CMD_DEBUG);
            if (reply.length < 2 || reply.payload[0] != REPLY_OK)
                throw std::runtime_error("Unexpected diagnostic reply");
            std::cout.write(reinterpret_cast<const char *>(reply.payload + 1), reply.length - 1);
            std::cout << '\n';
        } else {
            auto reply = request(port, CMD_STATUS);
            require(reply, 26);
            if (command == "status") status(reply);
            else if (command == "list") list(port, reply.payload[20]);
            else read_event(port, sequence, Wire_Get16(reply.payload+21), command == "export");
        }
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
