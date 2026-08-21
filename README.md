# BluPulse - 演唱会荧光棒魔改

> 把演唱会的一次性荧光棒，改成手机能调色的蓝牙灯棒。

ESP32-C3 + 一颗 WS2812B + 锂电池，用微信小程序调颜色、亮度和灯效。

[![License](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)
[![Release](https://img.shields.io/github/v/release/Chestnutye/BluPulse-Firmware)](../../releases)
[![Platform](https://img.shields.io/badge/platform-ESP32--C3-red.svg)](https://www.espressif.com/en/products/socs/esp32-c3)

在邓紫棋南昌站带回来了几根荧光棒，按教程尝试 433 扫频失败，最后索性直接魔改——把原厂控制板整个换掉。
完整的折腾过程和踩坑记录写在这里：[**把演唱会荧光棒改成蓝牙灯棒**](https://blogbyme.cn/2026/08/18/752.html)。

**它能做什么**

- 免配对，打开小程序自动搜索，点一下就连
- 纯色 / 呼吸 / 彩虹循环 / 闪烁 / 彩虹呼吸，五种灯效
- 待机 6.2 mA，开了 light sleep
- 用浏览器就能烧录，不装任何工具链

## 成品展示

<!-- 图片放在 images/ 目录下；把根目录的 1.jpg / 2.jpg / 3.jpg 分别改名放进去即可 -->

<table>

<tr>
    <td width="50%"><img src="images/showcase-1.jpg" alt="原厂荧光棒"></td>
    <td width="50%"><img src="images/showcase-2.jpg" alt="拆开后的内部"></td>
  </tr>
  <tr>
    <td><b>改造后外观</b><br>和原板几乎一致 多了开关孔和电池充电口</td>
    <td><b>改造后的内部</b><br>从左到右依次是 WS2812B ESP32-C3 SuperMini、401130 锂电、充放电一体板。</td>
  </tr>
</table>

<p align="center">
  <img src="images/showcase-3.jpg" width="720" alt="小程序控制实拍">
</p>

<p align="center">
  <b>小程序控制</b><br>
  色环拖到哪儿，灯就是什么颜色，下面一排是灯效和亮度。延迟基本感觉不到。
</p>

<!--
还想加图就照这个格式接着写：

<p align="center">
  <img src="images/showcase-4.jpg" width="720" alt="替换成你的描述">
</p>
<p align="center"><b>小标题</b><br>一句话说明这张图。</p>
-->

## 用小程序控制

控制端是微信小程序，微信扫码打开：

<img src="images/miniprogram-qrcode.jpg" width="200" alt="BluPulse 小程序码">

打开后自动搜索附近的灯，列表里点一下就连上，不需要配对码。设备名是 `BluPulse-XXXX`，后面四位取自芯片 MAC，同一块板永远不变。

## 烧录固件

需要准备：

- 一块 ESP32-C3 开发板（我用的是 SuperMini，其他 C3 板也行）
- 一根**能传数据**的 USB 线（很多线只能充电，插上电脑没反应多半是线的问题）
- Chrome 或 Edge 浏览器（Safari、Firefox 不支持 Web Serial，烧不了）

**第一步，下载固件。** 到 [Releases](../../releases) 下载 `blupulse-lowpower-vX.Y.Z-merged.bin`。

**第二步，让板子进下载模式。** 按住 `BOOT` 键不放 → 按一下 `RST` 键 → 松开 `BOOT`。

> 这一步不能省。本固件开了 light sleep，跑起来之后 USB 会从电脑上消失，看着像板子坏了，其实是睡着了。所以每次烧录前都要手动进一次下载模式。

**第三步，打开烧录网页。** 进入 [ESP Launchpad](https://espressif.github.io/esp-launchpad/)，切到 **DIY** 标签页。

**第四步，选文件。** 芯片选 `ESP32-C3`，Flash 地址填 `0x0`，文件选刚下载的那个 merged bin。

**第五步，连接并烧录。** 点 `Connect`，在弹出的串口列表里选 `USB JTAG/serial debug unit`（Windows 上可能显示为 `USB Serial Device`），然后点 `Program` 开始烧。

**第六步，拔插一次 USB。** 灯亮起紫色（40% 亮度）就说明成功了，接着扫码用小程序连它。

<details>
<summary>烧不进去 / 烧完不亮，看这里</summary>

- **网页里点 Connect 没有任何设备**：线不对（换一根能传数据的），或者没进下载模式（重做第二步）。
- **烧录中途报错断开**：换个 USB 口，别用扩展坞。
- **烧完了灯不亮**：先确认 WS2812B 的数据线接的是 `GPIO8`，电源接的是 `5V` 不是 `3V3`；再确认灯的 DIN 端（WS2812B 有方向，接反了不亮）。
- **小程序扫不到设备**：安卓需要打开系统定位服务，否则微信扫描会静默返回空列表；另外设备一旦被连上就停止广播，检查是不是已经被另一台手机连着了。
- **烧完之后板子再也认不出来了**：正常，light sleep 把 USB 睡掉了，按第二步进下载模式即可。

</details>

## 接线

| ESP32-C3 | WS2812B                  |
| -------- | ------------------------ |
| GPIO8    | DIN（串一个 330Ω 电阻） |
| GND      | GND                      |
| 5V       | VDD                      |

- 电源正负极之间并一颗 **100 µF 电容**，吸收开灯瞬间的电流尖峰。
- 一颗灯满亮约 60 mA，开发板的 5V 脚直接带得动，不用外接电源。
- **GPIO8 是 strapping 引脚。** SuperMini 上那颗板载蓝色 LED 的电路是 GPIO8 唯一的上拉来源，如果为了省电把它拆掉，必须补一颗 **10 kΩ 上拉到 3V3**，否则复位时引脚悬空、电平随机，表现为"烧录明明成功，板子却时好时坏"。
- 换引脚只改 `firmware/src/config.h` 里的 `LED_PIN`，重新编译即可。别用 GPIO2 / GPIO9（同样是 strapping 脚）。

电池部分我用的是淘宝上一块超小体积的充放电一体板（带充电保护，5V 输出），锂电和板子一起塞进了原来的应援棒外壳里。

## 自己编译

用 [PlatformIO](https://platformio.org/)：

```bash
cd firmware
pio run -e lowpower -t upload    # 上板版本，开 light sleep
pio run -e debug -t upload       # 开发版本，有串口日志
pio device monitor               # 115200
```

`lowpower` 把 Arduino 当作 ESP-IDF 组件来编（Arduino 预编译框架写死了 `CONFIG_PM_ENABLE=n`，不这样做开不了 light sleep），**第一次编译要从源码编整个 ESP-IDF，很慢**。改了 `sdkconfig.defaults` 之后要先 `rm -f sdkconfig.lowpower` 再编，否则改动不生效。

## 目录

```
firmware/
├── platformio.ini        三个 env：debug / release / lowpower
├── sdkconfig.defaults    lowpower 专用，light sleep 全部开关都在这
└── src/
    ├── config.h          引脚、限流、广播间隔、上电默认颜色，要改的都在这
    ├── main.cpp          BLE 服务端 + 主循环
    ├── protocol.h        帧解析
    └── effects.cpp       五种灯效
```

## License

[MIT](LICENSE)
