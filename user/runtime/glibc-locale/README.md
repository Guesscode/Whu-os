# C.UTF-8 运行时数据

`localedata` 收录 Ubuntu 24.04 `locales` 2.39-0ubuntu8.12（源包 `glibc`）的原始文本输入。
包含 `C`、递归引用的 LC_CTYPE 与 transliteration 定义及压缩的 UTF-8 字符映射。
文件保留发行包原文和许可声明。各输入 SHA-256 列于 [sources.json](sources.json)，发行包版权和
LGPL 2.1 全文见 [COPYRIGHT](COPYRIGHT) 和 [COPYING.LIB](COPYING.LIB)。
[Ubuntu 源包](https://launchpad.net/ubuntu/+source/glibc/2.39-0ubuntu8.12)

构建先校验上游输入，再把 `translit_emojis` 规则左侧的字面字符在临时副本中转为
`<UXXXX>` 或 `<UXXXXXXXX>`。Ubuntu 22.04 的 `localedef` 2.35 可识别这种写法，
Ubuntu 24.04 的 2.39 生成相同归档。所有转写规则和上游源文件散列均保留。
`localedef` 从该副本离线生成全部 12 类及标准小端 `locale-archive`。
构建继续按 [sources.json](sources.json) 的固定大小与 SHA-256 校验实际归档。
`python3 user/runtime/glibc-locale/build.py <输出目录>/locale.gz` 生成无时间戳的单成员 gzip。
两种目标架构共用小端数据格式。glibc 套件入口临时将归档解包至 p3 上对应的系统 locale 目录。
