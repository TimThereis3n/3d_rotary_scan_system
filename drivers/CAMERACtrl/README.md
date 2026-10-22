### 目录结构

CAMERACtrl/
├── CMakeLists.txt
├── README.md
├── include/
│ ├── camera.h # 相机类声明
│ ├── opencv\_include/ # OpenCV 头文件
│ └── pylon\_include/ # Pylon SDK 头文件
├── src/
│ └── camera.cpp # 相机类实现
├── bin/ # 运行时 DLL
│ ├── PylonBase\_v10.dll
│ ├── PylonUsb\_v10\_TL.dll
│ ├── ProducerU3V.cti
│ ├── opencv\_world455.dll
│ └── ...
├── lib/ # 静态库
│ ├── PylonBase\_v10.lib
│ └── opencv\_world455.lib
└── Sample/
└── runBasler.cpp # 交互式控制台示例

### 依赖

* Windows x64
* Visual Studio 2022 (MSVC)
* CMake >= 3.10
* Basler Pylon SDK
* OpenCV 4.5.5
* Basler USB 相机

### 编译

mkdir build \&\& cd build
cmake -G "Visual Studio 17 2022" -A x64 ..
cmake --build . --config Release

### API

CameraParams	            		相机参数（曝光、增益、触发源、图片数量等）
TriggerSource	            		触发源枚举（Line1/Line3/Line4/Software）
BaslerCamera()	            		构造函数，自动初始化 Pylon 运行时
\~BaslerCamera() 	        	析构函数，自动释放资源
init(params)	            		初始化相机，枚举设备并应用参数
stop()	                    		停止抓图，释放资源
isGrabbing()	            		查询是否正在抓图
isTriggerReady()	       		查询触发是否就绪
captureSingleShot(folder)	立即拍摄一张照片（不依赖外部触发）
captureBatch(folder, count)	批量抓图，等待外部触发信号
enableTriggerMode(source)	启用外部触发模式，可选择 Line1\~Line4 或 Software
stopTriggerMode()	        	停止触发模式
TRIGGER\_LINE1	            	光耦输入 Line1
TRIGGER\_LINE3	           	GPIO输入 Line3
TRIGGER\_LINE4	            	GPIO输入 Line4
TRIGGER\_SOFTWARE	        软件触发
