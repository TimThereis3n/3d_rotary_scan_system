# 依赖与来源

不把 Android SDK、Gradle、JDK、Maven缓存或第三方安装包提交到仓库。

| 依赖 | 用途 | 来源/许可 |
| --- | --- | --- |
| Android SDK/API36 | Android构建及平台API | [Android官方](https://developer.android.com/studio)，SDK许可 |
| Gradle8.13 | 构建 | [Gradle](https://gradle.org/)，Apache-2.0 |
| Android Gradle Plugin8.13.2 | APK构建 | [Android构建文档](https://developer.android.com/build/releases/about-agp)，Apache-2.0 |
| Kotlin2.2.21 | 手机端语言与标准库 | [JetBrains Kotlin](https://github.com/JetBrains/kotlin)，Apache-2.0 |
| ZXing core3.5.3 | 无Google Play依赖的二维码编解码 | [ZXing](https://github.com/zxing/zxing)，Apache-2.0 |
| JUnit4.13.2 | JVM测试 | [JUnit4](https://github.com/junit-team/junit4)，EPL-1.0 |
| AndroidX Test runner1.6.2/ext junit1.2.1 | Android仪器测试，非主App运行依赖 | [AndroidX Test](https://github.com/android/android-test)，Apache-2.0 |
| Python标准库 | 发布服务 | [Python](https://www.python.org/)，PSF许可 |
| OpenSSL（系统现有版本） | 初始化本地TLS证书 | [OpenSSL](https://www.openssl.org/)，按实际系统版本许可 |
| qrcode8.2 | 本地生成配对二维码，Windows服务包内置运行源码 | [python-qrcode](https://github.com/lincolnloop/python-qrcode)，BSD-3-Clause，完整声明见service/qr_vendor/LICENSE-qrcode.txt |
| pypng0.20220715.0 | 纯Python输出二维码PNG，Windows服务包内置运行源码 | [PyPNG](https://gitlab.com/drj11/pypng)，MIT，许可见service/qr_vendor/LICENSE-pypng.txt |
| colorama0.4.6（Windows可选） | qrcode控制台依赖 | [Colorama](https://github.com/tartley/colorama)，BSD-3-Clause |

依赖使用固定版本。保留上游许可和依赖归档中的声明；面向应用商店发布前需再次检查完整传递依赖及分发要求。本版本不包含拓竹SDK、厂商账号或非公开打印协议实现。
