#pragma once

#include <FastLED.h>
#include "protocol.h"

// 算出这一帧这颗灯该显示的颜色。基于 millis() 推进，内部绝不 delay()。
// nowMs 由调用方传入，保证同一帧内所有计算用的是同一个时间点。
//
// 只有一颗灯，所以这里返回单个颜色而不是往数组里填——
// 没有"沿灯带展开"的空间维度，效果全部是时间维度上的变化。
CRGB renderEffect(const LedState &st, uint32_t nowMs);
