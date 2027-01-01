// SPDX-License-Identifier: Apache-2.0
#pragma once

struct Zone {
    const char* name;
    TemperatureType type;
};

inline constexpr Zone kZones[] = {
    {"lvts-ts1-0", TemperatureType::CPU},
    {"lvts-ts1-1", TemperatureType::CPU},
    {"lvts-ts2-0", TemperatureType::CPU},
    {"lvts-ts2-1", TemperatureType::CPU},
    {"lvts-ts3-0", TemperatureType::CPU},
    {"lvts-ts3-1", TemperatureType::CPU},
    {"lvts-ts3-2", TemperatureType::CPU},
    {"lvts-ts3-3", TemperatureType::CPU},
    {"lvts-ts4-0", TemperatureType::NPU},
    {"lvts-ts4-1", TemperatureType::NPU},
    {"lvts-ts5-0", TemperatureType::GPU},
    {"lvts-ts5-1", TemperatureType::GPU},
    {"lvts-ts6-0", TemperatureType::UNKNOWN},
    {"lvts-ts6-1", TemperatureType::UNKNOWN},
    {"lvts-ts7-0", TemperatureType::UNKNOWN},
    {"lvts-ts7-1", TemperatureType::UNKNOWN},
    {"lvts-ts7-2", TemperatureType::UNKNOWN},
    {"lvts-max", TemperatureType::UNKNOWN},
    {"board-ntc-thermal", TemperatureType::UNKNOWN},
    {"mtktscharger", TemperatureType::UNKNOWN},
};

struct Cooler {
    const char* name;
    CoolingType type;
};

inline constexpr Cooler kCoolers[] = {
    {"cpufreq-cpu0", CoolingType::CPU},
    {"cpufreq-cpu4", CoolingType::CPU},
    {"cpufreq-cpu7", CoolingType::CPU},
    {"devfreq-13000000.mali", CoolingType::GPU},
};
