#pragma once

#include <Arduino.h>

// ============================================================
// BluPulse BLE 帧协议 —— 与小程序端的实现一一对应
// 完整说明见仓库根目录 README 里的「BLE 协议」一节
//
//   [0]      0xA5      帧头
//   [1]      cmd
//   [2]      len       payload 字节数
//   [3..]    payload
//   [3+len]  checksum  前面所有字节的 XOR
// ============================================================

static const uint8_t FRAME_HEAD = 0xA5;

static const uint8_t CMD_SET_POWER  = 0x01;
static const uint8_t CMD_SET_COLOR  = 0x02;
static const uint8_t CMD_SET_BRIGHT = 0x03;
static const uint8_t CMD_SET_EFFECT = 0x04;
static const uint8_t CMD_SET_ALL    = 0x05;
static const uint8_t CMD_QUERY      = 0x10;

static const uint8_t NOTIFY_STATE   = 0x81;

// 0 纯色 / 1 呼吸 / 2 彩虹循环 / 3 闪烁 / 4 彩虹呼吸。
// 只有一颗灯，所以没有沿灯带展开的空间效果（彩虹流水、跑马灯已删）。
static const uint8_t EFFECT_COUNT = 5;

// 灯的完整状态。SET_ALL 与 STATE 通知的 payload 就是这七个字节的顺序。
struct LedState {
  uint8_t on;
  uint8_t r;
  uint8_t g;
  uint8_t b;
  uint8_t bright;
  uint8_t effect;
  uint8_t speed;
};

inline uint8_t frameChecksum(const uint8_t *buf, size_t lenWithoutChecksum) {
  uint8_t x = 0;
  for (size_t i = 0; i < lenWithoutChecksum; i++) x ^= buf[i];
  return x;
}

// 校验并解析一帧。合法则把 cmd / payload 指针 / payload 长度写出去。
inline bool parseFrame(const uint8_t *buf, size_t size,
                       uint8_t &cmd, const uint8_t *&payload, uint8_t &payloadLen) {
  if (size < 4) return false;                    // 最短帧：头+cmd+len+校验
  if (buf[0] != FRAME_HEAD) return false;

  uint8_t len = buf[2];
  if (size < (size_t)len + 4) return false;      // 载荷不完整

  if (frameChecksum(buf, len + 3) != buf[len + 3]) return false;

  cmd = buf[1];
  payload = buf + 3;
  payloadLen = len;
  return true;
}

// 组一帧到 out，返回总字节数。out 至少要有 len+4 字节。
inline size_t buildFrame(uint8_t *out, uint8_t cmd, const uint8_t *payload, uint8_t len) {
  out[0] = FRAME_HEAD;
  out[1] = cmd;
  out[2] = len;
  for (uint8_t i = 0; i < len; i++) out[3 + i] = payload[i];
  out[3 + len] = frameChecksum(out, len + 3);
  return len + 4;
}

// 组一帧 STATE 通知（0x81），payload 与 SET_ALL 同构。
inline size_t buildStateFrame(uint8_t *out, const LedState &s) {
  uint8_t payload[7] = { s.on, s.r, s.g, s.b, s.bright, s.effect, s.speed };
  return buildFrame(out, NOTIFY_STATE, payload, 7);
}
