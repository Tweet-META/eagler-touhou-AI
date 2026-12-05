# 五作的本地合作预览

星莲船提供“系统”选项，默认“AI 不开碟”，避让所有飞碟碎片。“按颜色开碟”只在共享槽内已有两枚同色碎片时补第三枚：红／绿收固定同色碎片或已变为同色的变色碎片，蓝色只收固定蓝色碎片。颜色不对的变色碎片保持距离等待，避免靠近冻结颜色。空槽、一枚、两枚异色或已有大飞碟时均避让碎片，不主动开彩碟。碎片避让在无敌期间也生效；弹幕安全仍优先。

星莲船的大飞碟未喂饱且剩余时间超过 4 秒时，AI 会优先避开可能打到大飞碟的射击。喂饱或剩余 4 秒时恢复攻击。

绀珠传的“系统”默认使用“主动擦弹”，可切换到“普通回避”。主动擦弹优先跟随附近的慢弹和可以同时擦到的弹群，并参考每颗弹已积累的擦弹时间。两人的本章擦弹合计到 300 后，AI 停止主动追弹，下章重新计算。同一颗弹累计擦满 45 帧会掉落 +5 擦弹道具，章节结算按游戏规则计算残机碎片。

队友用尽残机变成幽灵后，有备用残机的 AI 会尝试靠近，进入范围后停火并用游戏原有的低速键连按手势救援。碰到弹幕时会先避让。

运行 `npm start`，打开 [本地预览](http://127.0.0.1:8144/preview.html)。选择作品、难度、起始关卡与两名玩家的机体，然后点击开始。起始关卡后的流程按游戏原来的规则继续。永夜抄可直接选择四面或终面的分支。P1 使用方向键、Z、Shift、X 和 Esc，P2 为 AI。AI 实力与配合方式可随时调整，高级选项保留各项参数。

先使用 Emscripten 构建每作的本地预览内核。

```sh
npm run build:preview -- --game=th08 --source=/path/to/eagler-touhou --emsdk=/path/to/emsdk
npm run package:preview -- --game=th08 --assets=build/preview-assets.json
```

作品参数支持 `th08`、`th10`、`th11`、`th12`、`th15`。资源配置使用本机路径，例如

```json
{
  "fonts": "/private/fonts",
  "titles": {
    "th08": {"archive": "/private/th08.dat"},
    "th10": {"archive": "/private/th10.dat"},
    "th11": {"archive": "/private/th11.dat"},
    "th12": {"archive": "/private/prepared/th12.data"},
    "th15": {"archive": "/private/th15.dat"}
  }
}
```

字体目录使用上游 SDL 打包所需的 `msgothic.ttc`、`unifont.otf`、`simhei.ttf`、`blend.bin`、`codepages.bin` 和 `cp932.bin`。星莲船使用上游准备好的 DATA。其他四作使用原版日文 DAT。可给各作配置 `music` 数组，每项包含本机 `file` 和原生挂载 `path`，省略时使用无音乐模式。

构建在独立的 `build/preview-modules` 源码副本中安装本地输入通道。真人输入和 AI 输入在同一帧提交给原生多人输入历史，然后进入原来的模拟和结算流程。预览内核在本地直接准备两人会话，服务器连接入口仅作为本地启动流程使用。扩展的线上构建使用 `build/online-modules`。

本机游戏资源、打包文件及字体保存在 Git 忽略的 `web/previews` 下。浏览器存档按各作原生存储命名空间保存。
