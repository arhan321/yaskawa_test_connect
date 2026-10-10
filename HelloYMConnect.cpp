
#include "YMConnect.h"
#include <iostream>
#include <iomanip>
#include <chrono>
#include <thread>
#include <csignal>

volatile std::sig_atomic_t running = 1;

void stopMonitoring(int)
{
    running = 0;
}

void printDuration(long long totalSeconds)
{
    std::cout << std::setfill('0')
              << std::setw(2) << totalSeconds / 3600 << ":"
              << std::setw(2) << (totalSeconds % 3600) / 60 << ":"
              << std::setw(2) << totalSeconds % 60
              << std::setfill(' ');
}

int main()
{
    std::signal(SIGINT, stopMonitoring);

    const char* robotIP = "192.168.255.1";

    const char* axisNames[6] = {
        "S", "L", "U", "R", "B", "T"
    };

    StatusInfo status{};

    // =====================================
    // 1. CONNECT TO YRC1000
    // =====================================
    MotomanController* robot =
        YMConnect::OpenConnection(robotIP, status);

    if (status.StatusCode != 0 || robot == nullptr)
    {
        std::cerr << "[ERROR] Connection failed: "
                  << status << "\n";

        if (robot != nullptr)
            YMConnect::CloseConnection(robot);

        return 1;
    }

    auto startTime = std::chrono::steady_clock::now();

    // =====================================
    // 2. REAL-TIME MONITORING
    // =====================================
    while (running)
    {
        PositionData positionData{};
        TorqueData torqueData{};
        ActiveAlarms alarmData{};
        TimeData servoTimeData{};

        // CURRENT POSITION
        StatusInfo positionStatus =
            robot->ControlGroup->ReadPositionData(
                ControlGroupId::R1,
                CoordinateType::Pulse,
                0,
                0,
                positionData
            );

        // MOTOR TORQUE
        StatusInfo torqueStatus =
            robot->ControlGroup->ReadTorqueData(
                ControlGroupId::R1,
                torqueData
            );

        // ACTIVE ALARMS
        StatusInfo alarmStatus =
            robot->Faults->GetActiveAlarms(alarmData);

        // =====================================
        // SERVO POWER ON TIME - R1
        // =====================================
StatusInfo servoTimeStatus =
    robot->Status->ReadOperatingTimes(
        ControlGroupId::R1,
        TimeType::ServoPowerOnTimeRobot,
        servoTimeData
    );

        // MONITORING SESSION TIMER
        auto now = std::chrono::steady_clock::now();

        long long sessionSeconds =
            std::chrono::duration_cast<
                std::chrono::seconds
            >(now - startTime).count();

        // REFRESH TERMINAL
        std::cout << "\033[2J\033[H";

        std::cout << "========================================\n";
        std::cout << " YASKAWA SP210 - RMS MONITORING\n";
        std::cout << "========================================\n";
        std::cout << "Controller : YRC1000\n";
        std::cout << "Robot      : SP210\n";
        std::cout << "IP Address : " << robotIP << "\n";
        std::cout << "========================================\n";

        // =====================================
        // 3. CURRENT POSITION
        // =====================================
        std::cout << "\n CURRENT POSITION - PULSE\n";
        std::cout << "----------------------------------------\n";

        if (positionStatus.StatusCode == 0)
        {
            for (int i = 0; i < 6; i++)
            {
                std::cout << axisNames[i]
                          << " Axis : "
                          << std::fixed
                          << std::setprecision(0)
                          << positionData.axisData[i]
                          << " pulses\n";
            }
        }
        else
        {
            std::cout << "[ERROR] "
                      << positionStatus << "\n";
        }

        // =====================================
        // 4. MOTOR TORQUE
        // =====================================
        std::cout << "\n MOTOR TORQUE - SLURBT\n";
        std::cout << "----------------------------------------\n";

        if (torqueStatus.StatusCode == 0)
        {
            for (int i = 0; i < 6; i++)
            {
                std::cout << axisNames[i]
                          << " Axis : "
                          << torqueData.axisData[i]
                          << "\n";
            }
        }
        else
        {
            std::cout << "[ERROR] "
                      << torqueStatus << "\n";
        }

        // =====================================
        // 5. ACTIVE ALARMS
        // =====================================
        std::cout << "\n ACTIVE ALARM STATUS\n";
        std::cout << "----------------------------------------\n";

        if (alarmStatus.StatusCode == 0)
        {
            std::cout << alarmData << "\n";
        }
        else
        {
            std::cout << "[ERROR] "
                      << alarmStatus << "\n";
        }

        // =====================================
        // 6. ALARM HISTORY - TEXT ONLY
        // =====================================
        std::cout << "\n ALARM HISTORY\n";
        std::cout << "----------------------------------------\n";
        std::cout << "Status          : NOT MONITORED\n";
        std::cout << "History Records : NOT AVAILABLE\n";
        std::cout << "Last Alarm      : NOT AVAILABLE\n";

        // =====================================
        // 7. OPERATING TIME - YRC1000
        // =====================================
        std::cout << "\n OPERATING TIME - YRC1000\n";
        std::cout << "----------------------------------------\n";

        if (servoTimeStatus.StatusCode == 0)
        {
            std::cout << "Servo Power Time (R1) : "
                      << servoTimeData.elapsedTime
                      << "\n";
        }
        else
        {
            std::cout << "Servo Power Time (R1) : READ FAILED\n";
            std::cout << "[ERROR] "
                      << servoTimeStatus << "\n";
        }

        std::cout << "Monitoring Session    : ";
        printDuration(sessionSeconds);
        std::cout << "\n";

        std::cout << "----------------------------------------\n";
        std::cout << "Refresh : Approximately 1 second\n";
        std::cout << "Press CTRL+C to stop\n";
        std::cout << "========================================\n";
        std::cout << std::flush;

        if (running)
        {
            std::this_thread::sleep_for(
                std::chrono::seconds(1)
            );
        }
    }

    // =====================================
    // 8. CLOSE CONNECTION
    // =====================================
    YMConnect::CloseConnection(robot);

    std::cout << "\n[INFO] Monitoring stopped.\n";
    std::cout << "[INFO] Connection closed.\n";

    return 0;
}
