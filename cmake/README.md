# CMake 辅助脚本

此目录提供应用构建使用的 CMake helper，不是独立应用程序。

| 文件 | 用途 |
| --- | --- |
| RuntimeDeps.cmake | 为 Windows 采集目标复制相机 Pylon/OpenCV 和 DLP Cypress 运行时 DLL |
| DeployGuiPclRuntime.cmake | 分析 PCL DLL 的传递依赖，并将运行时文件部署到 GUI 可执行文件目录 |

## RuntimeDeps.cmake

应用在建立可执行目标后 include 此文件，再按需要调用 copy_camera_runtime_deps(target) 或 copy_dlp_runtime_deps(target)。函数仅在 Windows 生效；源 DLL 不存在时会给出 warning 并跳过复制。目标目录随所选 CMake 配置的可执行文件路径确定。

源 DLL 位于各设备驱动本地依赖目录，通常被 .gitignore 排除。构建前要确认相应 Pylon、OpenCV 和 Cypress 文件已由安装提供；缺失运行时文件可能导致程序启动失败。

## DeployGuiPclRuntime.cmake

此脚本以传入的 PCL 库定位 DLL 搜索目录，调用 CMake 的运行时依赖分析，并将解析出的 DLL 复制到指定输出目录。未解析依赖或复制失败会中止配置/构建，避免静默产生不完整部署目录。

Qt 运行库和插件由 Qt 的部署工具单独处理；此脚本不替代 windeployqt。PCL、Qt、MSVC 的架构和构建配置必须一致。
