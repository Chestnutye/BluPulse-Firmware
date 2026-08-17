#include <Arduino.h>
#include <NimBLEDevice.h>
#include <FastLED.h>

#ifdef CONFIG_PM_ENABLE
#include <esp_pm.h>
#endif

// esp_read_mac()：IDF 4.x 在 esp_system.h，IDF 5.x 挪到了 esp_mac.h
#include <esp_system.h>
#if __has_include(<esp_mac.h>)
#include <esp_mac.h>
#endif

#include "config.h"
#include "protocol.h"
#include "effects.h"

// ============================================================
// 日志
//
// release 版把 USB CDC 关掉省电（见 platformio.ini），那时候 Serial 输出
// 无处可去，这些调用要在编译期就消失，否则白白占 flash 和 CPU。
// ============================================================

#if BLUPULSE_DEBUG
  #define LOG_BEGIN()  do { Serial.begin(115200); delay(200); } while (0)
  #define LOG(...)     Serial.printf(__VA_ARGS__)
#else
  #define LOG_BEGIN()  do {} while (0)
  #define LOG(...)     do {} while (0)
#endif

// ============================================================
// 状态共享
//
// BLE 写回调跑在 NimBLE 的 host task 上，渲染跑在 Arduino 的 loop task 上，
// 两个任务并发访问 g_state。用 spinlock 保护，临界区里只做结构体拷贝，
// 不做任何耗时操作。
// ============================================================

static portMUX_TYPE g_stateMux = portMUX_INITIALIZER_UNLOCKED;

static LedState g_state = {
  DEFAULT_ON, DEFAULT_R, DEFAULT_G, DEFAULT_B,
  DEFAULT_BRIGHT, DEFAULT_EFFECT, DEFAULT_SPEED
};

static volatile bool g_notifyPending = false;  // 需要向手机回报状态
static volatile bool g_connected = false;

// 状态被改过、需要重新出图。
// 纯色/关灯时画面是静止的，只有这个标志置位才值得再 show() 一次。
static volatile bool g_dirty = true;           // 上电先画一次

// 主循环所在任务。BLE 回调里用它把主循环立刻叫醒，
// 这样「静止时睡长觉」不会牺牲任何响应速度。
static TaskHandle_t g_loopTask = nullptr;

static inline void wakeLoop() {
  if (g_loopTask) xTaskNotifyGive(g_loopTask);
}

// 只有一颗灯。FastLED 的接口按数组设计，这里就是长度为 1 的数组。
static CRGB g_led;

static NimBLECharacteristic *g_notifyChar = nullptr;
static NimBLEServer *g_server = nullptr;

// g_connHandle 只在连接回调里写、主循环里读，配合 g_connected 判断有效性。
static volatile uint16_t g_connHandle = 0;
// 连接参数是否已下发过（每次连接只发一次）
static volatile bool g_connApplied = false;

// ============================================================
// BLE 回调
// ============================================================

class ServerCallbacks : public NimBLEServerCallbacks {
  void onConnect(NimBLEServer *server, ble_gap_conn_desc *desc) override {
    (void)server;
    g_connHandle = desc->conn_handle;
    g_connected = true;
    g_connApplied = false;   // 由主循环下发一次连接参数
    wakeLoop();
    LOG("[BLE] 已连接\n");
  }

  void onDisconnect(NimBLEServer *server) override {
    (void)server;
    g_connected = false;
    g_connApplied = false;
    LOG("[BLE] 已断开，重新开始广播\n");
    // 不重启广播的话，断开后设备就再也扫不到了
    NimBLEDevice::startAdvertising();
    wakeLoop();
  }
};

class WriteCallbacks : public NimBLECharacteristicCallbacks {
  void onWrite(NimBLECharacteristic *characteristic) override {
    NimBLEAttValue val = characteristic->getValue();
    const uint8_t *raw = val.data();
    size_t size = val.length();

    uint8_t cmd = 0;
    const uint8_t *payload = nullptr;
    uint8_t payloadLen = 0;

    if (!parseFrame(raw, size, cmd, payload, payloadLen)) {
      LOG("[BLE] 丢弃非法帧，长度 %u\n", (unsigned)size);
      return;
    }

    // 关键：这里只更新状态变量，绝不碰 LED。
    // FastLED.show() 会关中断，在 BLE 回调里跑会阻塞协议栈导致连接不稳。
    portENTER_CRITICAL(&g_stateMux);
    switch (cmd) {
      case CMD_SET_ALL:
        if (payloadLen >= 7) {
          g_state.on     = payload[0] ? 1 : 0;
          g_state.r      = payload[1];
          g_state.g      = payload[2];
          g_state.b      = payload[3];
          g_state.bright = payload[4];
          g_state.effect = payload[5] < EFFECT_COUNT ? payload[5] : 0;
          g_state.speed  = payload[6];
        }
        break;

      case CMD_SET_POWER:
        if (payloadLen >= 1) g_state.on = payload[0] ? 1 : 0;
        break;

      case CMD_SET_COLOR:
        if (payloadLen >= 3) {
          g_state.r = payload[0];
          g_state.g = payload[1];
          g_state.b = payload[2];
        }
        break;

      case CMD_SET_BRIGHT:
        if (payloadLen >= 1) g_state.bright = payload[0];
        break;

      case CMD_SET_EFFECT:
        if (payloadLen >= 2) {
          g_state.effect = payload[0] < EFFECT_COUNT ? payload[0] : 0;
          g_state.speed  = payload[1];
        }
        break;

      case CMD_QUERY:
        break;  // 不改状态，只触发下面的回报

      default:
        break;
    }
    portEXIT_CRITICAL(&g_stateMux);

    // SET_ALL 是拖色轮时的高频指令，每帧都 notify 会白白占用连接带宽，
    // 手机端也不需要——它自己就是状态的来源。只有 QUERY 才回报。
    if (cmd == CMD_QUERY) g_notifyPending = true;

    // 状态可能变了，叫醒主循环重新出图。
    // 主循环平时是睡着的（静止时睡到 IDLE_TICK_MS），全靠这一下保证跟手。
    g_dirty = true;
    wakeLoop();
  }
};

// ============================================================
// 设备名
//
// "BluPulse-XXXX"，XXXX 取自 BT MAC 的末两字节。
// 一屋子人一起用的时候，列表里全是同名的 "BluPulse" 根本没法选，
// 加了编号才知道哪根是自己的。
//
// MAC 来自 efuse，读它不需要先初始化蓝牙，所以可以在 NimBLEDevice::init()
// 之前就把名字拼好。
// ============================================================

static char g_deviceName[32];

static void buildDeviceName() {
#ifdef BLUPULSE_NAME_SUFFIX
  snprintf(g_deviceName, sizeof(g_deviceName), "%s-%s", DEVICE_NAME, BLUPULSE_NAME_SUFFIX);
#else
  uint8_t mac[6] = {0};
  // 取 BT MAC 而不是 WiFi STA MAC：这根本来就是个纯蓝牙设备，
  // 万一以后要拿名字里的编号跟抓包里的地址对上，同源才对得上。
  if (esp_read_mac(mac, ESP_MAC_BT) != ESP_OK) {
    snprintf(g_deviceName, sizeof(g_deviceName), "%s", DEVICE_NAME);
    return;
  }
  snprintf(g_deviceName, sizeof(g_deviceName), "%s-%02X%02X", DEVICE_NAME, mac[4], mac[5]);
#endif
}

// ============================================================
// 连接间隔
//
// 连上之后请求一次快档就不再动了，理由见 config.h 里的实测记录。
//
// 也不用 slave latency 省电：latency 允许从机跳过连接事件不听，
// 而这盏灯是纯粹的接收方，跳过就等于命令延迟，正好是最不想要的。
// ============================================================

static void applyConnParams() {
  if (!g_connected || g_server == nullptr || g_connApplied) return;
  // 间隔单位 1.25ms，超时单位 10ms
  g_server->updateConnParams(g_connHandle,
                             CONN_FAST_MIN_MS * 4 / 5, CONN_FAST_MAX_MS * 4 / 5,
                             0,
                             CONN_TIMEOUT_MS / 10);
  g_connApplied = true;
  LOG("[BLE] 连接间隔已设为 %d~%dms\n", CONN_FAST_MIN_MS, CONN_FAST_MAX_MS);
}

// ============================================================
// setup / loop
// ============================================================

void setup() {
  LOG_BEGIN();
  LOG("\n[BluPulse] 启动\n");

  g_loopTask = xTaskGetCurrentTaskHandle();

  // CPU 是这块板子上最大的常量开销，且这点负载根本用不到 160MHz。
  // 必须在 BLE 初始化之前处理，否则蓝牙的时钟分频是按旧主频算的。
#ifdef CONFIG_PM_ENABLE
  // lowpower env：交给电源管理器做动态调频 + 自动 light sleep。
  // 这里不能再调 setCpuFrequencyMhz——那是直接改时钟寄存器，
  // 会和 PM 自己的调频打架。
  esp_pm_config_esp32c3_t pm = {
    .max_freq_mhz = CPU_FREQ_MHZ,
    .min_freq_mhz = 40,          // C3 的主晶振频率，light sleep 时降到这里
    .light_sleep_enable = true,  // 只有这一行才真正开启自动 light sleep
  };
  esp_pm_configure(&pm);
  LOG("[PM] 动态调频 + light sleep 已开启（%d/40MHz）\n", CPU_FREQ_MHZ);
#else
  // 普通 Arduino 框架：没有 PM，只能静态降频
  setCpuFrequencyMhz(CPU_FREQ_MHZ);
#endif

  FastLED.addLeds<LED_TYPE, LED_PIN, COLOR_ORDER>(&g_led, 1)
      .setCorrection(TypicalLEDStrip);
  FastLED.setMaxPowerInVoltsAndMilliamps(PSU_VOLTS, MAX_MILLIAMPS);
  FastLED.clear(true);

  buildDeviceName();
  NimBLEDevice::init(g_deviceName);

  // 无配对、无密码、无绑定。
  // 这三个 false 加上特征值不带 _ENC / _AUTHEN 标志，才能做到
  // 小程序点一下就连上，不弹系统配对框。
  NimBLEDevice::setSecurityAuth(false, false, false);

  // 房间内用灯不需要打那么远，降发射功率省电
  NimBLEDevice::setPower(BLE_TX_POWER);

  // 争取更大的 MTU。当前帧只有 11 字节用不上，但协商成功没有坏处，
  // 以后加分段控制指令时就需要了。
  NimBLEDevice::setMTU(185);

  NimBLEServer *server = NimBLEDevice::createServer();
  g_server = server;   // applyConnParams() 要用
  server->setCallbacks(new ServerCallbacks());

  NimBLEService *service = server->createService(SERVICE_UUID);

  NimBLECharacteristic *writeChar = service->createCharacteristic(
      CHAR_WRITE_UUID,
      NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR);
  writeChar->setCallbacks(new WriteCallbacks());

  g_notifyChar = service->createCharacteristic(
      CHAR_NOTIFY_UUID,
      NIMBLE_PROPERTY::NOTIFY);

  service->start();

  NimBLEAdvertising *advertising = NimBLEDevice::getAdvertising();

  // 广播包和扫描响应包各自只有 31 字节，这里手动分配，不让库自己猜：
  //
  //   主包：flags 3B + 128 位 Service UUID 18B = 21B
  //   扫描响应：设备名 2+13 = 15B
  //
  // Service UUID **必须**在主包里。小程序用
  // startBluetoothDevicesDiscovery({ services: [...] }) 过滤扫描，
  // 主包里没有这个 UUID 就完全扫不到，而且不会报任何错误。
  //
  // 名字则必须让给扫描响应：主包剩下的 10 字节装不下
  // "BluPulse-A3F2"（名字 AD 要 2+13 字节）。以前叫 "BluPulse" 时
  // 刚好是 8 字节、正好塞得下，加了编号就超了。
  // 塞不下时 ble_gap_adv_set_fields() 直接返回 EMSGSIZE、广播根本起不来，
  // 所以这里显式分开写，而不是靠库的自动回退。
  NimBLEAdvertisementData advData;
  advData.setFlags(BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP);
  advData.setCompleteServices(NimBLEUUID(SERVICE_UUID));
  advertising->setAdvertisementData(advData);

  NimBLEAdvertisementData scanData;
  scanData.setName(g_deviceName);
  advertising->setScanResponse(true);
  advertising->setScanResponseData(scanData);
  // 不设的话 NimBLE 用 30~60ms 的快速广播，没连接时电台一直在高频发包。
  // 参数单位是 0.625ms，所以 ms 要乘 8/5。
  advertising->setMinInterval(ADV_INTERVAL_MIN_MS * 8 / 5);
  advertising->setMaxInterval(ADV_INTERVAL_MAX_MS * 8 / 5);
  advertising->start();

  LOG("[BLE] 开始广播，设备名 %s\n", g_deviceName);
  LOG("[LED] 单颗，引脚 GPIO%d，限流 %dmA\n", LED_PIN, MAX_MILLIAMPS);
}

void loop() {
  const uint32_t frameInterval = 1000 / TARGET_FPS;

  LedState st;
  bool needNotify;
  bool dirty;
  portENTER_CRITICAL(&g_stateMux);
  st = g_state;
  needNotify = g_notifyPending;
  dirty = g_dirty;
  g_notifyPending = false;
  g_dirty = false;
  portEXIT_CRITICAL(&g_stateMux);

  if (needNotify && g_connected && g_notifyChar != nullptr) {
    uint8_t frame[16];
    size_t n = buildStateFrame(frame, st);
    g_notifyChar->setValue(frame, n);
    g_notifyChar->notify();
  }

  // 关灯、或纯色效果 —— 画面是静止的，画一次就够了。
  // 这是省电的关键：以前不管画面变不变都 60fps 无脑 show()，
  // CPU 永远没有连续的空闲时间。
  const bool animated = st.on && st.effect != 0;

  if (animated || dirty) {
    // 亮度交给 FastLED 统一处理：它带 gamma 校正和功率限制，
    // 比直接把 RGB 值乘系数好得多——后者在低亮度下色偏和色阶断层都很明显。
    FastLED.setBrightness(st.bright);
    g_led = renderEffect(st, millis());
    FastLED.show();
  }

  applyConnParams();

  // 动态效果按帧率睡，静止时睡到下一次心跳。
  // 两种情况下 BLE 写回调都能用 xTaskNotifyGive 立刻打断这个等待，
  // 所以睡得久 ≠ 反应慢。
  const uint32_t waitMs = animated ? frameInterval : IDLE_TICK_MS;
  ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(waitMs));
}
