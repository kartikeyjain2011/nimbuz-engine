/*
 * NimbusStream SDK — NvCodecSDK Logger Global
 *
 * NVIDIA's NvDecoder.cpp uses the ck() macro from NvCodecUtils.h which
 * calls check() -> LOG(FATAL). The LOG() macro requires a global
 * simplelogger::Logger *logger pointer.
 *
 * We define it as nullptr. The Logger.h LogTransaction class handles
 * nullptr logger gracefully by falling back to std::cout.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#include "../../../third_party/NvCodecSDK/Utils/Logger.h"

// Satisfy the extern declaration in NvCodecUtils.h / Logger.h
simplelogger::Logger *logger = nullptr;
