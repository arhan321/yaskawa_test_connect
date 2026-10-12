// RMS Yaskawa - YMConnect Read-Only Collector (C++17)
// Target: SP210 / YRC1000, one controller per process for initial DOJO validation.
// No robot-motion, servo-control, variable-write, or alarm-reset commands.
#include "YMConnect.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

volatile std::sig_atomic_t running = 1;
void stopMonitoring(int) { running = 0; }

struct Config {
    std::string ip = "192.168.255.1";
    std::string robotId = "YASKAWA_SP210_DOJO";
    std::string outputDir = "./data";
    int pollMs = 1000;
    int alarmMs = 5000;
    int operatingMs = 60000;
    int reconnectMs = 5000;
    bool screen = true;
};

std::string utcNow() {
    const auto now = std::chrono::system_clock::now();
    const auto millis = std::chrono::duration_cast<std::chrono::milliseconds>(
        now.time_since_epoch()) % 1000;
    const std::time_t seconds = std::chrono::system_clock::to_time_t(now);
    std::tm utc{};
    gmtime_r(&seconds, &utc); // Ubuntu/Linux
    std::ostringstream out;
    out << std::put_time(&utc, "%Y-%m-%dT%H:%M:%S")
        << '.' << std::setw(3) << std::setfill('0') << millis.count() << 'Z';
    return out.str();
}

std::string utcDay() { return utcNow().substr(0, 10); }

std::string jsonQuote(const std::string& input) {
    std::ostringstream out;
    out << '"';
    for (unsigned char ch : input) {
        switch (ch) {
            case '"': out << "\\\""; break;
            case '\\': out << "\\\\"; break;
            case '\n': out << "\\n"; break;
            case '\r': out << "\\r"; break;
            case '\t': out << "\\t"; break;
            default:
                if (ch < 0x20) {
                    out << "\\u" << std::hex << std::setw(4)
                        << std::setfill('0') << static_cast<int>(ch)
                        << std::dec << std::setfill(' ');
                } else {
                    out << static_cast<char>(ch);
                }
        }
    }
    out << '"';
    return out.str();
}

std::string statusText(const StatusInfo& status) {
    std::ostringstream out;
    out << status;
    return out.str();
}

// A valid SDK response can be numerically zero without having any active alarms.
// Never interpret a communication failure as "healthy".
struct Reading {
    bool attempted = false;
    bool ok = false;
    int statusCode = -1;
    std::string message = "not_polled";
    std::string sampledAt;

    void success(const StatusInfo& status) {
        attempted = true;
        ok = true;
        statusCode = status.StatusCode;
        message = statusText(status);
        sampledAt = utcNow();
    }
    void failure(const StatusInfo& status) {
        attempted = true;
        ok = false;
        statusCode = status.StatusCode;
        message = statusText(status);
        sampledAt = utcNow();
    }
    void exception(const std::string& reason) {
        attempted = true;
        ok = false;
        statusCode = -2;
        message = reason;
        sampledAt = utcNow();
    }
};

struct Snapshot {
    Reading position;
    Reading torque;
    Reading alarms;
    Reading operatingTime;
    std::optional<std::array<double, 6>> pulses;
    std::optional<std::array<double, 6>> torques;
    std::optional<std::string> alarmText;
    std::optional<std::string> servoTimeRaw;
};

class JsonlWriter {
public:
    explicit JsonlWriter(std::string directory, const std::string& robotId)
        : directory_(std::move(directory)) {
        for (char ch : robotId) {
            if ((ch >= 'A' && ch <= 'Z') ||
                (ch >= 'a' && ch <= 'z') ||
                (ch >= '0' && ch <= '9') || ch == '_' || ch == '-')
                safeRobotId_ += ch;
            else safeRobotId_ += '_';
        }
        fs::create_directories(directory_);
    }

    bool append(const std::string& record) {
        const std::string day = utcDay();
        if (day != day_) {
            stream_.close();
            day_ = day;
            const auto file = fs::path(directory_) / ("rms_collector_" + safeRobotId_ + "_" + day + ".jsonl");
            stream_.open(file, std::ios::app);
        }
        if (!stream_.is_open()) return false;
        stream_ << record << '\n';
        stream_.flush();
        return stream_.good();
    }
private:
    std::string directory_;
    std::string safeRobotId_;
    std::string day_;
    std::ofstream stream_;
};

std::string readingJson(const Reading& reading) {
    std::ostringstream out;
    out << "{\"attempted\":" << (reading.attempted ? "true" : "false")
        << ",\"ok\":" << (reading.ok ? "true" : "false")
        << ",\"status_code\":" << reading.statusCode
        << ",\"message\":" << jsonQuote(reading.message)
        << ",\"sampled_at_utc\":";
    if (reading.sampledAt.empty()) out << "null";
    else out << jsonQuote(reading.sampledAt);
    out << '}';
    return out.str();
}

std::string axesJson(const std::optional<std::array<double, 6>>& data, int precision) {
    if (!data) return "null";
    const std::array<const char*, 6> names = {"S", "L", "U", "R", "B", "T"};
    std::ostringstream out;
    out << '{';
    for (size_t i = 0; i < names.size(); ++i) {
        if (i) out << ',';
        out << jsonQuote(names[i]) << ':';
        if (std::isfinite((*data)[i])) {
            out << std::fixed << std::setprecision(precision) << (*data)[i];
        } else {
            out << "null";
        }
    }
    out << '}';
    return out.str();
}

std::string telemetryJson(const Config& cfg, const Snapshot& s, uint64_t sequence,
                          long long uptimeSeconds) {
    std::ostringstream out;
    out << "{\"schema_version\":1,\"type\":\"telemetry\""
        << ",\"timestamp_utc\":" << jsonQuote(utcNow())
        << ",\"robot_id\":" << jsonQuote(cfg.robotId)
        << ",\"controller_model\":\"YRC1000\""
        << ",\"robot_model\":\"SP210\""
        << ",\"ip\":" << jsonQuote(cfg.ip)
        << ",\"sequence\":" << sequence
        << ",\"collector_uptime_s\":" << uptimeSeconds
        << ",\"position\":{\"status\":" << readingJson(s.position)
        << ",\"unit\":\"pulse\",\"axes\":" << axesJson(s.pulses, 0) << '}'
        << ",\"torque\":{\"status\":" << readingJson(s.torque)
        << ",\"unit\":\"sdk_raw\",\"axes\":" << axesJson(s.torques, 4) << '}'
        << ",\"active_alarms\":{\"status\":" << readingJson(s.alarms)
        << ",\"sdk_text\":";
    if (s.alarmText) out << jsonQuote(*s.alarmText);
    else out << "null";
    out << "},\"servo_power_on_time\":{\"status\":" << readingJson(s.operatingTime)
        << ",\"sdk_raw\":";
    if (s.servoTimeRaw) out << jsonQuote(*s.servoTimeRaw);
    else out << "null";
    out << "}}";
    return out.str();
}

std::string eventJson(const Config& cfg, const std::string& state,
                      const std::string& message) {
    return "{\"schema_version\":1,\"type\":\"connection\",\"timestamp_utc\":" +
        jsonQuote(utcNow()) + ",\"robot_id\":" + jsonQuote(cfg.robotId) +
        ",\"ip\":" + jsonQuote(cfg.ip) + ",\"state\":" + jsonQuote(state) +
        ",\"message\":" + jsonQuote(message) + "}";
}

void waitMs(int ms) {
    const auto finish = Clock::now() + std::chrono::milliseconds(ms);
    while (running && Clock::now() < finish) {
        const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
            finish - Clock::now()).count();
        if (remaining > 0) std::this_thread::sleep_for(
            std::chrono::milliseconds(std::min<long long>(remaining, 100)));
    }
}

int readNumber(const std::string& value, const std::string& flag, int min, int max) {
    try {
        size_t used = 0;
        const int n = std::stoi(value, &used);
        if (used != value.size() || n < min || n > max) throw std::out_of_range("range");
        return n;
    } catch (...) {
        throw std::runtime_error(flag + " must be integer " + std::to_string(min) +
                                 ".." + std::to_string(max));
    }
}

Config parseArgs(int argc, char** argv) {
    Config cfg;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            std::cout << "RMS YMConnect collector (read-only)\n"
                      << "  --ip IP                     Controller IP (default 192.168.255.1)\n"
                      << "  --robot-id ID               Unique robot label\n"
                      << "  --output DIR                JSONL directory (default ./data)\n"
                      << "  --poll-ms N                 Position/torque: 1000..60000 (default 1000)\n"
                      << "  --alarm-ms N                Alarms: 1000..300000 (default 5000)\n"
                      << "  --operating-ms N            Servo hours: 1000..3600000 (default 60000)\n"
                      << "  --reconnect-ms N            Retry: 1000..60000 (default 5000)\n"
                      << "  --no-screen                 Disable full-screen refresh\n";
            std::exit(0);
        }
        if (arg == "--no-screen") { cfg.screen = false; continue; }
        if (i + 1 >= argc) throw std::runtime_error("Missing value for " + arg);
        const std::string v = argv[++i];
        if (arg == "--ip") cfg.ip = v;
        else if (arg == "--robot-id") cfg.robotId = v;
        else if (arg == "--output") cfg.outputDir = v;
        else if (arg == "--poll-ms") cfg.pollMs = readNumber(v, arg, 1000, 60000);
        else if (arg == "--alarm-ms") cfg.alarmMs = readNumber(v, arg, 1000, 300000);
        else if (arg == "--operating-ms") cfg.operatingMs = readNumber(v, arg, 1000, 3600000);
        else if (arg == "--reconnect-ms") cfg.reconnectMs = readNumber(v, arg, 1000, 60000);
        else throw std::runtime_error("Unknown option: " + arg);
    }
    if (cfg.ip.empty() || cfg.robotId.empty() || cfg.outputDir.empty())
        throw std::runtime_error("ip, robot-id and output must not be empty");
    return cfg;
}

void printReading(const std::string& title, const Reading& status) {
    std::cout << title << ": " << (status.ok ? "OK" : "UNAVAILABLE")
              << " (" << status.statusCode << ", last="
              << (status.sampledAt.empty() ? "never" : status.sampledAt) << ")\n";
    if (!status.ok) std::cout << "  Detail: " << status.message << '\n';
}

void printScreen(const Config& cfg, const Snapshot& s, uint64_t sequence,
                 long long uptimeSeconds) {
    if (!cfg.screen) return;
    std::cout << "\033[2J\033[H"
              << "========== RMS YASKAWA READ-ONLY COLLECTOR ==========\n"
              << "Robot: " << cfg.robotId << " | SP210 / YRC1000 | " << cfg.ip << '\n'
              << "Sample: " << sequence << " | UTC: " << utcNow()
              << " | Uptime: " << uptimeSeconds << " s\n"
              << "-----------------------------------------------------\n";
    printReading("POSITION (PULSE)", s.position);
    if (s.pulses) {
        const char* names[] = {"S", "L", "U", "R", "B", "T"};
        for (size_t i = 0; i < 6; ++i)
            std::cout << "  " << names[i] << ": " << std::fixed
                      << std::setprecision(0) << (*s.pulses)[i] << " pulse\n";
    }
    printReading("TORQUE (SDK RAW)", s.torque);
    if (s.torques) {
        const char* names[] = {"S", "L", "U", "R", "B", "T"};
        for (size_t i = 0; i < 6; ++i)
            std::cout << "  " << names[i] << ": " << std::fixed
                      << std::setprecision(4) << (*s.torques)[i] << '\n';
    }
    printReading("ACTIVE ALARMS", s.alarms);
    if (s.alarmText) std::cout << *s.alarmText << '\n';
    printReading("SERVO ON TIME (R1)", s.operatingTime);
    if (s.servoTimeRaw) std::cout << "  SDK value: " << *s.servoTimeRaw << '\n';
    std::cout << "-----------------------------------------------------\n"
              << "JSONL: " << cfg.outputDir << "/rms_collector_<robot-id>_YYYY-MM-DD.jsonl\n"
              << "Ctrl+C to stop.  No commands sent to robot.\n" << std::flush;
}

void pollFast(MotomanController* robot, Snapshot& s) {
    try {
        PositionData data{};
        StatusInfo st = robot->ControlGroup->ReadPositionData(
            ControlGroupId::R1, CoordinateType::Pulse, 0, 0, data);
        if (st.StatusCode == 0) {
            std::array<double, 6> values{};
            for (size_t i = 0; i < values.size(); ++i)
                values[i] = static_cast<double>(data.axisData[i]);
            s.pulses = values;
            s.position.success(st);
        } else { s.pulses.reset(); s.position.failure(st); }
    } catch (const std::exception& e) {
        s.pulses.reset(); s.position.exception(e.what());
    } catch (...) {
        s.pulses.reset(); s.position.exception("unknown SDK exception");
    }

    try {
        TorqueData data{};
        StatusInfo st = robot->ControlGroup->ReadTorqueData(ControlGroupId::R1, data);
        if (st.StatusCode == 0) {
            std::array<double, 6> values{};
            for (size_t i = 0; i < values.size(); ++i)
                values[i] = static_cast<double>(data.axisData[i]);
            s.torques = values;
            s.torque.success(st);
        } else { s.torques.reset(); s.torque.failure(st); }
    } catch (const std::exception& e) {
        s.torques.reset(); s.torque.exception(e.what());
    } catch (...) {
        s.torques.reset(); s.torque.exception("unknown SDK exception");
    }
}

void pollAlarms(MotomanController* robot, Snapshot& s) {
    try {
        ActiveAlarms data{};
        StatusInfo st = robot->Faults->GetActiveAlarms(data);
        if (st.StatusCode == 0) {
            std::ostringstream out;
            out << data;
            s.alarmText = out.str();
            s.alarms.success(st);
        } else { s.alarmText.reset(); s.alarms.failure(st); }
    } catch (const std::exception& e) {
        s.alarmText.reset(); s.alarms.exception(e.what());
    } catch (...) {
        s.alarmText.reset(); s.alarms.exception("unknown SDK exception");
    }
}

void pollOperatingTime(MotomanController* robot, Snapshot& s) {
    try {
        TimeData data{};
        StatusInfo st = robot->Status->ReadOperatingTimes(
            ControlGroupId::R1, TimeType::ServoPowerOnTimeRobot, data);
        if (st.StatusCode == 0) {
            std::ostringstream out;
            out << data.elapsedTime;
            s.servoTimeRaw = out.str();
            s.operatingTime.success(st);
        } else { s.servoTimeRaw.reset(); s.operatingTime.failure(st); }
    } catch (const std::exception& e) {
        s.servoTimeRaw.reset(); s.operatingTime.exception(e.what());
    } catch (...) {
        s.servoTimeRaw.reset(); s.operatingTime.exception("unknown SDK exception");
    }
}

int main(int argc, char** argv) {
    std::signal(SIGINT, stopMonitoring);
    std::signal(SIGTERM, stopMonitoring);

    try {
        const Config cfg = parseArgs(argc, argv);
        JsonlWriter writer(cfg.outputDir, cfg.robotId);
        const auto launched = Clock::now();
        uint64_t sequence = 0;
        std::cout << "[INFO] RMS collector started; robot=" << cfg.robotId
                  << " ip=" << cfg.ip << " (read-only)\n";

        while (running) {
            StatusInfo connectStatus{};
            MotomanController* robot = nullptr;
            try { robot = YMConnect::OpenConnection(cfg.ip.c_str(), connectStatus); }
            catch (const std::exception& e) {
                std::cerr << "[SDK ERROR] OpenConnection: " << e.what() << '\n';
            } catch (...) {
                std::cerr << "[SDK ERROR] OpenConnection: unknown exception\n";
            }

            if (connectStatus.StatusCode != 0 || robot == nullptr) {
                const std::string msg = robot == nullptr && connectStatus.StatusCode == 0
                    ? "OpenConnection returned nullptr"
                    : statusText(connectStatus);
                if (robot) YMConnect::CloseConnection(robot);
                std::cerr << "[OFFLINE] " << msg << "; retry in "
                          << cfg.reconnectMs << " ms\n";
                if (!writer.append(eventJson(cfg, "offline", msg))) {
                    std::cerr << "[FATAL] Cannot write JSONL file\n";
                    return 2;
                }
                waitMs(cfg.reconnectMs);
                continue;
            }

            std::cout << "[CONNECTED] " << cfg.ip << '\n';
            if (!writer.append(eventJson(cfg, "connected", "YMConnect connection opened"))) {
                YMConnect::CloseConnection(robot);
                std::cerr << "[FATAL] Cannot write JSONL file\n";
                return 2;
            }

            Snapshot snapshot;
            int consecutiveFastFailures = 0;
            auto nextFast = Clock::now();
            auto nextAlarm = nextFast;
            auto nextOperating = nextFast;
            bool lost = false;

            while (running) {
                auto now = Clock::now();
                bool fastDue = now >= nextFast;
                if (fastDue) {
                    pollFast(robot, snapshot);
                    nextFast = Clock::now() + std::chrono::milliseconds(cfg.pollMs);
                    if (!snapshot.position.ok && !snapshot.torque.ok)
                        ++consecutiveFastFailures;
                    else
                        consecutiveFastFailures = 0;
                }
                now = Clock::now();
                if (now >= nextAlarm) {
                    pollAlarms(robot, snapshot);
                    nextAlarm = Clock::now() + std::chrono::milliseconds(cfg.alarmMs);
                }
                now = Clock::now();
                if (now >= nextOperating) {
                    pollOperatingTime(robot, snapshot);
                    nextOperating = Clock::now() + std::chrono::milliseconds(cfg.operatingMs);
                }

                if (fastDue) {
                    const long long uptime = std::chrono::duration_cast<std::chrono::seconds>(
                        Clock::now() - launched).count();
                    if (!writer.append(telemetryJson(cfg, snapshot, ++sequence, uptime))) {
                        std::cerr << "[FATAL] Cannot write JSONL file\n";
                        YMConnect::CloseConnection(robot);
                        return 2;
                    }
                    printScreen(cfg, snapshot, sequence, uptime);
                    if (!cfg.screen && sequence % 10 == 0)
                        std::cout << "[SAMPLE] seq=" << sequence
                                  << " pos=" << snapshot.position.ok
                                  << " torque=" << snapshot.torque.ok
                                  << " alarm=" << snapshot.alarms.ok
                                  << " time=" << snapshot.operatingTime.ok << '\n';
                }

                // Heuristic only: both verified fast reads failed three cycles in a row.
                // An unsupported single feature is NOT treated as a disconnected controller.
                if (consecutiveFastFailures >= 3) {
                    lost = true;
                    std::cerr << "[RECONNECT] Position and torque both failed 3 cycles\n";
                    break;
                }
                waitMs(100);
            }

            YMConnect::CloseConnection(robot);
            if (!writer.append(eventJson(cfg, lost ? "reconnecting" : "stopped",
                                         lost ? "3 consecutive fast-poll failures" : "operator shutdown"))) {
                std::cerr << "[FATAL] Cannot write JSONL file\n";
                return 2;
            }
            if (lost && running) waitMs(cfg.reconnectMs);
        }
        std::cout << "[INFO] Collector stopped cleanly\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "[FATAL] " << e.what() << '\n';
        return 1;
    }
}
