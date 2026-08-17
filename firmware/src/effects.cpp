#include "effects.h"

// speed(0-255) 映射成"每毫秒推进多少个 8 位相位单位"。
// 除以 4096 让 speed=128 时呼吸周期约 4 秒，手感接近常见氛围灯。
static inline uint8_t phase8(uint32_t nowMs, uint8_t speed) {
  uint32_t rate = 1 + (uint32_t)speed;           // 避免 speed=0 时完全静止
  return (uint8_t)((nowMs * rate) / 4096);
}

// 呼吸曲线。用 cubicwave8 而不是 sin8：低亮度段停留更久，
// 视觉上更接近真实呼吸，纯 sin 在暗处过得太快。
static inline uint8_t breathScale(uint32_t nowMs, uint8_t speed) {
  return scale8(cubicwave8(phase8(nowMs, speed)), 255);
}

CRGB renderEffect(const LedState &st, uint32_t nowMs) {
  if (!st.on) return CRGB::Black;

  const CRGB base(st.r, st.g, st.b);

  switch (st.effect) {
    // ---- 0 纯色 ----
    default:
    case 0:
      return base;

    // ---- 1 呼吸 ----
    case 1: {
      // 下限压到 8 而不是 0：全黑的那一瞬间会显得像闪断，留一点底亮更自然
      uint8_t s = qadd8(breathScale(nowMs, st.speed), 8);
      CRGB c = base;
      c.nscale8_video(s);
      return c;
    }

    // ---- 2 彩虹循环 ----
    // 灯带版本是沿着灯珠铺一圈色相（fill_rainbow），一颗灯上没有这个空间维度，
    // 只保留时间维度：色相随时间转。
    case 2:
      return CHSV(phase8(nowMs, st.speed), 255, 255);

    // ---- 3 闪烁 ----
    case 3: {
      // 灯带版本靠 fadeToBlackBy 直接衰减像素数组，单颗灯每帧都是重新算的，
      // 没有"上一帧的像素"可衰减，所以把亮度残留存在这个静态变量里。
      // 只有一颗灯、只有一个渲染任务，不需要加锁。
      static uint8_t level = 0;
      level = scale8(level, 208);                // ≈ fadeToBlackBy(48)
      // speed 越大触发越密。用 random8 而不是定时触发，避免看出周期规律。
      if (random8() < (st.speed >> 2) + 8) level = 255;
      CRGB c = base;
      c.nscale8_video(level);
      return c;
    }

    // ---- 4 彩虹呼吸 ----
    case 4: {
      CRGB c = CHSV(phase8(nowMs, st.speed), 255, 255);
      c.nscale8_video(qadd8(breathScale(nowMs, st.speed), 8));
      return c;
    }
  }
}
