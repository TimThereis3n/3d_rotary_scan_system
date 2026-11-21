# 配对二维码运行组件

来源是本项目构建目录中已有的官方发行包：`qrcode==8.2` 与 `pypng==0.20220715.0`。仅复制 Python 运行源码，排除测试、命令行入口和缓存；不包含 Python 解释器、SDK、安装包、凭据或生成的二维码。

`scan_service.py` 优先从此目录导入，以 PyPNG 输出连接码 PNG，不依赖所选 Python 是否安装 Pillow 或二维码库。CMake 会将本目录随 Windows GUI 复制到 `mobile_service/qr_vendor`。初始化身份及 HTTPS 仍使用用户选择的 Python/OpenSSL；不修改全局 Python 环境。

上游许可证完整保留在 `LICENSE-qrcode.txt`（含上游来源声明）和 `LICENSE-pypng.txt`。可选 Pillow/SVG 模块按上游源码保留，配对流程只使用纯 Python PNG 后端，不分发任何 Pillow 二进制。
