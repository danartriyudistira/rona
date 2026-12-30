#pragma once

#include <cstdint>

namespace rona::stage::defaults {

// Project/format
inline constexpr int kFormatVersion = 3;
inline constexpr const char* kFormatName = "rona-stage-mapping";

// Canvas / Screen sizes
inline constexpr int kCanvasWidth = 1920;
inline constexpr int kCanvasHeight = 1080;
inline constexpr int kScreenWidth = 1920;
inline constexpr int kScreenHeight = 1080;
inline constexpr int kMinCanvasSize = 16;
inline constexpr int kMaxCanvasSize = 16384;
inline constexpr int kMaxScreenDim = 8192;

// Source timings / fallback
inline constexpr int kStaleTimeoutMs = 1500;
inline constexpr int kMinStaleTimeoutMs = 50;
inline constexpr int kMaxStaleTimeoutMs = 60000;
inline constexpr int kMinDelayMs = 0;
inline constexpr int kMaxDelayMs = 1000;

// Transform / crop / masks / mesh limits
inline constexpr float kMinRectSize = 0.001f;
inline constexpr float kMaxRectExtent = 8.0f;
inline constexpr float kMaxCoordinate = 8.0f;
inline constexpr float kMaxPolygonCoordinate = 4.0f;
inline constexpr float kMinScale = 0.001f;
inline constexpr float kMaxScale = 8.0f;
inline constexpr float kMaxColorMultiplier = 4.0f;
inline constexpr float kMinGamma = 0.1f;
inline constexpr float kMaxGamma = 8.0f;
inline constexpr float kMaxEdgeBlendWidth = 0.5f;
inline constexpr float kMaxCrop = 0.95f;
inline constexpr float kMaxCropDrag = 0.94f;
inline constexpr float kDefaultBlendGamma = 2.2f;
inline constexpr float kMinVisibleFraction = 0.01f;
inline constexpr float kMinEdgeBlendPower = 0.1f;
inline constexpr float kMaxEdgeBlendPower = 8.0f;
inline constexpr float kEdgeBlendPowerDefault = 2.0f;
inline constexpr float kEdgeBlendLuminanceDefault = 0.5f;
/// Two slice input bounds count as touching a side when within this normalized tolerance.
inline constexpr float kSoftEdgeTouchEps = 0.001f;
inline constexpr int kMaxMaskPoints = 256;
inline constexpr int kMaxMeshNodes = 64;
inline constexpr int kMaxFineTuneScale = 4;

// IPC / transport
inline constexpr const char* kRonaOutputChannel = "Local\\RonaStageMapping_RonaOutput";
inline constexpr const char* kBridgeChannelPrefix = "Local\\RonaStageMapping_Bridge_";
inline constexpr const char* kSharedMemoryPrefix = "shm:";
inline constexpr int kMaxFrameWidth = 4096;
inline constexpr int kMaxFrameHeight = 2160;
inline constexpr std::uint32_t kSharedFrameMagic = 0x52534D31u; // "RSM1"
inline constexpr int kWebPollIntervalMs = 1000;
inline constexpr int kWebMjpegRetryMs = 250;
inline constexpr int kWebErrorRetryMs = 500;
inline constexpr int kDefaultImageIntervalMs = 33;

// New Stage layer placement (OBS-like centered default).
inline constexpr float kNewLayerInset = 0.1f;
inline constexpr float kNewLayerSize = 0.8f;
inline constexpr float kDuplicateLayerOffset = 0.04f;

// Editor preview / UI cadence (source polling, list/status refresh, CPU fallback).
inline constexpr int kPreviewStageMaxDim = 640;
inline constexpr int kPreviewScreenMaxDim = 480;
inline constexpr int kUiTickMs = 33;
inline constexpr int kOutputThrottleTicks = 3;
inline constexpr int kStatusRefreshMs = 300;

// Stage list drag/drop and property ranges
inline constexpr double kMinCropPercent = 0.0;
inline constexpr double kMaxCropPercent = 95.0;
inline constexpr double kPositionMinPx = -16384.0;
inline constexpr double kPositionMaxPx = 32768.0;
inline constexpr double kSizeMinPx = 1.0;
inline constexpr double kSizeMaxPx = 32768.0;

} // namespace rona::stage::defaults
