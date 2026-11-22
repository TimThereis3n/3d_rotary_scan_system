"""Structured-light 3D reconstruction & local scanner knowledge base (stdlib-only)."""
from __future__ import annotations

from collections import Counter
import math
import re

KNOWLEDGE_ENTRIES = [
    {
        "id": "sl_t16_phase_shift_gray",
        "title": "T16 16帧相移与五位互补格雷码解码",
        "category": "编码与解码",
        "keywords": [
            "t16", "16帧", "t40", "18帧", "图案顺序", "相移", "格雷码", "互补格雷码",
            "五位", "5位", "半周期", "包裹相位", "调制度", "绝对相位", "展开",
            "竖缝", "边界恢复", "ps1", "gc5", "gc5_inv", "grouped", "append", "32π",
        ],
        "summary": "T16 采用 16 像素周期、4 步相移加 5 位半周期互补格雷码共 16 帧，结合 1-bit 边界恢复消除整周期边界竖缝。",
        "content": (
            "1. 图案顺序：本机默认 T16（t16-gc5，16像素周期，32π循环原点）grouped 顺序为 16 帧："
            "Black、White、GC1~GC5（正码 5 帧）、GC1_inv~GC5_inv（反码 5 帧）、PS1~PS4（四步相移 4 帧）；"
            "仅旧表兼容 append 顺序将 GC5/GC5_inv 放末尾，历史 T40 方案为 18 帧/40像素周期/6位码。\n"
            "2. 相位与调制度：A=I1-I3，B=I4-I2，包裹相位 φw=atan2(B,A) 归算到 [0,2π)，"
            "调制度 M=0.5*sqrt(A^2+B^2)；反光率与环境光直流项在差分中消去。\n"
            "3. 互补格雷码与去竖缝：第5位使格雷码周期变为相移周期的一半（半周期编码），"
            "以 g_i=(GC_i-GC_i_inv>0) 异或得编号 q，按 k=round((q+0.5)/2 - φw/(2π)) 展开绝对相位。"
            "半周期把码字跳变位置错开包裹相位 0/2π 跳变点；当仅 1 个 Gray 位未过置信门限时，"
            "比较两个候选编号若推出相同整周期且满足 0.05 rad 稳定性保护即予恢复，消除整周期边界无点云竖缝。"
        ),
    },
    {
        "id": "sl_optical_quality_gates",
        "title": "光学质量门限与深度图后处理参数",
        "category": "质量门限",
        "keywords": [
            "光学门限", "质量门限", "调制度", "闭合误差", "过曝", "饱和", "对比度",
            "white", "black", "245", "腐蚀", "mad", "离群", "深度后处理",
            "置信度", "空洞", "缺测", "opticalquality",
        ],
        "summary": "默认剔除过曝 >=245、对比度 <20、调制度 M<8（正规化 <0.20）、闭合误差 >0.20 与深度离群像素。",
        "content": (
            "1. 光学质量门限（默认启用）：\n"
            "- 过曝饱和：任一相移、格雷码或黑白参考像素灰度 >= 245 即剔除；\n"
            "- 黑白对比度：white - black >= 20（低于 20 常见于暗色吸光表面或阴影区，直接形成空洞）；\n"
            "- 相移调制度：M >= 8（正规化调制度 >= 0.20），四步闭合误差 <= 0.20；\n"
            "- 格雷码每位置信度：|GC_i - GC_i_inv| / 2 > 0.05 * (white - black)，多位不确定则置为 NaN。\n"
            "2. 深度图后处理：先用十字形邻域腐蚀 1 次去除边缘不稳定像素；"
            "再查 8 邻域，有效邻居 < 4 个则剔除，否则按局部中位数与 MAD 过滤：|Z - Z_median| > max(3 mm, 4*1.4826*MAD)。\n"
            "3. 诊断提示：单帧快速诊断模式下若关闭 opticalQuality 或 depthOptions，低调制与边界混合点会保留。"
        ),
    },
    {
        "id": "sl_calibration_depth_mapping",
        "title": "相机与相位-深度标定映射参数",
        "category": "系统标定",
        "keywords": [
            "标定", "depth_calibration", "camera_calibration", "native_runtime",
            "有效深度", "300", "500", "深度范围", "多项式", "畸变", "灵敏度",
            "dz/dφ", "整周", "20mm", "20 mm", "阶梯", "错码", "坐标系",
        ],
        "summary": "逐像素二次多项式将归一化绝对相位映射为 300~500 mm 相机 Z 深度，整周 ±2π 错码约跳变 18~21 mm。",
        "content": (
            "1. 标定文件：depth_calibration.mat（HDF5 存逐像素 coeffs_map[3,W,H]、phase_center、phase_scale、valid_mask）"
            "与 camera_calibration.yml / native_runtime.yml（配对 s9/q1 模型与 SHA256 校验）；"
            "支持 16 列分块流式读取或 246 MiB 标定 + 94 MiB 射线缓存。\n"
            "2. 深度映射：s=(φ_abs - phase_center)/phase_scale，Z=a*s^2 + b*s + c，"
            "仅保留 300 <= Z <= 500 mm（超出景深工作距会被截断为空洞）；"
            "先用 8 次迭代反解相机径向/切向畸变求归一化射线 (x,y,1)，再得相机坐标点 (Z*x, Z*y, Z)，单位 mm（X 右、Y 下、Z 前）。\n"
            "3. 相位敏感度：实测眼部/工作距典型 |dZ/dφ| ≈ 3.0~3.3 mm/rad；0.03 rad 偏差约 0.10 mm 深度误差，"
            "若发生整周 ±2π 解包裹错码，深度会突变约 18~21 mm（典型约 20 mm 阶梯错位）。"
        ),
    },
    {
        "id": "sl_interreflection_occlusion_artifacts",
        "title": "凹腔互反射突起与遮挡边扇出伪影分析",
        "category": "伪影诊断",
        "keywords": [
            "互反射", "眼窝", "瞳孔", "石膏", "向前突起", "光滑突起", "突起",
            "鼻梁", "扇出", "遮挡边界", "混合像素", "掠射", "次表面", "inspect_phase_roi",
            "统计滤波消不掉", "icp消不掉", "全局光传输", "周期缩短",
        ],
        "summary": "眼窝 0.3~1 mm 光滑前突主因是凹腔互反射导致的稳定相位偏置，邻域滤波与 ICP 均无法消除。",
        "content": (
            "1. 物理成因：深凹腔（如眼窝）内投影条纹在眉弓与眼球间多次互反射，相机同时收到直接光与二次反射光。"
            "多光路正弦叠加仍保持高调制度（如 0.41~0.70）与低闭合误差（<0.04），但相位稳定偏向更近表面："
            "仅 0.1~0.3 rad 偏置按 |dZ/dφ|≈3.2 mm/rad 即形成 0.3~1.0 mm 连续稠密前突。"
            "由于点云连续稠密且在单帧局部重建阶段已产生，统计离群滤波（只删稀疏孤立点）和刚体 ICP 均无法消除。\n"
            "2. 遮挡边扇出：鼻梁等深度跳变边处单像素混入近/远双表面光，若关闭深度后处理会形成向外扇出的过渡伪点片。\n"
            "3. 排查与改善：① 同姿态连拍 3~5 次并加 --save-validation-data --save-group-maps，用 inspect_phase_roi.py 核查调制度、闭合误差与周期号；"
            "② 确认已开启光学质量门控与深度腐蚀/MAD 剔除；③ 调整俯仰角避免掠射与深腔直照，或降低过强照明并对照多视角可见性融合。"
        ),
    },
    {
        "id": "sl_troubleshooting_playbook",
        "title": "常见扫描异常现象与本机排查速查",
        "category": "故障排查",
        "keywords": [
            "排查", "故障", "20mm", "阶梯错位", "错层", "整层错位", "大面积空洞", "空洞",
            "噪点", "飞点", "缺测", "过暗", "反光", "曝光", "led", "对焦",
        ],
        "summary": "对照 18~21 mm 整层阶梯错位、大面积空洞、局部前突与边界飞点定位具体光学与标定原因。",
        "content": (
            "1. 约 18~21 mm 整层阶梯错位：主因是绝对相位发生 ±2π 整周解包裹错码（常见于运动抖动、高反光拖尾、强环境杂散光或格雷正反码置信余量不足）。"
            "建议关闭强环境光、稳固转台夹具、确认 16 帧顺序与标定匹配。\n"
            "2. 局部大面积空洞/缺测：主因包括 pixel 饱和过曝（灰度>=245）、暗色/倾斜表面对比度 white-black<20 或调制度 M<8（正规化<0.20）、"
            "四步闭合误差>0.20、多位格雷码置信度<=0.05*(white-black)、工件超出 300~500 mm 有效景深、深度后处理八邻域有效点数 <4 被腐蚀剔除。\n"
            "3. 0.3~1.0 mm 光滑连续伪突：优先按凹腔互反射排查，调整相机-投影俯仰角与多视角支持验证，而非盲目加大滤波。\n"
            "4. 边缘扇出飞点：确认未禁用深度图 MAD 剔除（max(3 mm, 4*1.4826*MAD)），必要时开启 --t16-visibility 过滤空域冲突点。"
        ),
    },
    {
        "id": "sl_icp_axis_registration",
        "title": "旋转轴估计、Hybrid ICP 配准与验收门限",
        "category": "点云配准",
        "keywords": [
            "icp", "hybrid", "点到面", "point-to-plane", "旋转轴", "轴约束", "验收门限",
            "重叠率", "rmse", "30%", "5mm", "回溯", "pending", "partial", "部分配准",
            "标称角", "18度", "行向量", "scan_run.json",
        ],
        "summary": "Hybrid 模式先估计一致性旋转轴再按 -18° 名义角搜索，以 30% 双向重叠与 5 mm 裁剪 RMSE 等多条件验收。",
        "content": (
            "1. 双分辨率：单组后处理保留 0.2 mm 体素平均 + 24邻域/1.5σ 平方距离统计滤波（localPoints 用于融合），"
            "再降采样到 0.75/1.0 mm（icpPoints 用于配准）；行向量约定 P_j = P_i*R + t。\n"
            "2. Hybrid 流程：先取前最多 6 对相邻组做自由 Point-to-Plane ICP，若至少 3 对且占多数的轴方向在 3° 内一致则采纳估计轴，"
            "否则回退自由模式；约束轴模式按名义角 θ=-18°(i-j) 在 ±10° 搜 11 个初值（跨组 halfRange=max(10°,5°|i-j|)），"
            "保留最近 35% 对应点、12 邻域 PCA 法线，最多 40 迭代；约束失败时再回退自由 ICP（轴偏须 <=3°）。\n"
            "3. 验收门限：法方程非退化且变换正交（行列式≈1）、平移 <=2000 mm、5 mm 近邻双向重叠双方向均 >=30%、"
            "裁剪 30% 双向验证 RMSE <=5 mm、全局坐标 |XYZ|<=5000 mm。不以 ICP 收敛或低 RMSE 单独判成功；"
            "失败组暂记 Pending 待新组回溯，部分组未解决时输出 rotary_icp_partial.ply（退出码 2），诊断见 scan_run.json。"
        ),
    },
    {
        "id": "sl_symmetric_objects_registration",
        "title": "对称物体（球体/立方体/单平面）配准限制与改进",
        "category": "配准进阶",
        "keywords": [
            "对称", "无纹理", "球体", "立方体", "单平面", "gicp", "fpfh", "ransac",
            "朝向", "歧义", "法方程", "退化", "特征值", "标记", "夹具", "开环", "编码器",
        ],
        "summary": "对称几何缺乏唯一朝向约束，GICP/FPFH 无法凭空恢复真实姿态，须依赖标定运动先验与非对称夹具。",
        "content": (
            "1. 为何 GICP/FPFH 解不了：理想无纹理球体绕球心任意旋转几何不变，立方体存在 90° 等价对称姿态，单平面在面内平移和绕法线旋转方向欠约束。"
            "更换 GICP、FPFH/RANSAC 或全局位姿优化都无法从对称表面凭空创造真实朝向；低 RMSE 与高重叠也不等于找到了真实姿态。"
            "投影仪投射的条纹随视角固定在光路上，不能当作附着在物体上的固定纹理。\n"
            "2. 本系统保护措施：Point-to-Plane 求解会检查法方程特征值，几何欠约束时直接拒绝退化更新；"
            "同时受限于当前 PAN/TILT（8 方位×3 俯仰蛇形）为速度/时间开环控制，名义角度不等于高精度编码器真值。\n"
            "3. 正确改进顺序：① 实测标定 PAN/TILT 轴向、轴心、重复性与回差；② 为对称件加装随物体刚性旋转的可拆卸非对称标记夹具，配准后融合前再按 ROI 去掉夹具；"
            "③ 按球体半径/球心、立方体棱长/正交角分开验收。"
        ),
    },
    {
        "id": "sl_multiview_fusion_cleanup",
        "title": "多视角融合策略与自动去背景/转台清理",
        "category": "融合与清理",
        "keywords": [
            "多视角融合", "体素平均", "visibility", "可见性", "t16-visibility",
            "fusion_supported", "fusion_conflicting", "去背景", "去转台", "cleaned",
            "底面容差", "连通", "空台参考",
        ],
        "summary": "默认融合为全局 0.2 mm 体素平均；可选多视角深度可见性校验，GUI 默认沿 +Y 自动去转台与背景。",
        "content": (
            "1. 默认与可见性融合：完整或部分配准后按全局位姿拼接各 Registered 组（每组仅加入一次）做 0.2 mm 体素平均生成 rotary_icp_merged.ply。"
            "开启“额外导出多视角一致性筛选点云”（--t16-visibility）后另导出：fusion_supported.ply（至少两个不同 PAN 方位直接测量支持且无冲突）、"
            "fusion_unverified.ply（单方位细节）、fusion_conflicting.ply（比其他视角实测更靠近相机的空域冲突伪点）。\n"
            "2. 自动去背景与转台：GUI 完成后自动生成 *_cleaned.ply。默认沿参考相机 +Y 方向识别底面，剔除 0.8 mm 底面容差内及下方点，"
            "再按 2.0 mm 连通区域保留最大主体；单视角亦支持空台参考点云对比（1.2 mm 距离阈值），自动保留未清理原文件。"
        ),
    },
    {
        "id": "sl_mesh_flatbase_printing",
        "title": "网格化、平底倾斜底座拟合与 3D 打印导出",
        "category": "网格与打印",
        "keywords": [
            "网格化", "泊松", "poisson", "封闭网格", "局部网格", "贪婪三角化",
            "平底", "封底", "按底缘拟合平面", "底缘", "底面内缩", "内缩", "倾斜",
            "13度", "13°", "重叠面", "重叠三角形", "耳切", "方向冲突", "stl", "切片",
        ],
        "summary": "针对底缘倾斜与凹轮廓重叠面，GUI 默认启用封闭网格 + 底部填充 + 按底缘拟合平面，推荐 1 mm 内缩。",
        "content": (
            "1. 网格化参数：默认采样间距 0.30 mm（0 为不采样，上限 300 万点）、法线邻居 20；"
            "“封闭网格（含大开口）”使用 PCL Poisson（精细度默认 8，可调 6~12）并合并亚微米接缝；"
            "“局部网格（保留开口）”用贪婪三角化（默认最大边长 1.50 mm）。\n"
            "2. 13° 倾斜底座修复方案：当扫描件底缘相对 +Y 轴倾斜（如 cute 实测倾斜约 13.2°），旧纯轴向裁切封底会产生跨边方向冲突（277 条）与底盖重叠三角形（376 对）。"
            "现已在算法层改用双精度凹轮廓耳切（支持最多 16384 边界顶点并拒绝嵌套重叠），并由下包络 RANSAC+PCA 在选定底部方向 30° 内拟合真实底缘平面（如 cute 拟合 RMSE 0.206 mm，边界边=0、重叠=0）。\n"
            "3. GUI 推荐设置：选择“封闭网格（含大开口）”，保持勾选“底部填充”与“按底缘拟合平面”，底部方向选 Y 正向，“底面内缩”先设 1.00 mm（0 mm 易留底缘噪点，2 mm 多减约 1 mm 模型高度）。"
            "导出为 STL（单位 mm），切片时将新平底放平到热床即可。"
        ),
    },
    {
        "id": "sl_accuracy_benchmark",
        "title": "标准件几何精度实测指标（2026-11-16）",
        "category": "精度指标",
        "keywords": [
            "几何精度", "精度指标", "标准球", "校准直径", "38.095", "立方体", "正交误差",
            "面夹角", "平面板", "峰谷值", "p95", "p99", "截尾", "rmse", "实测精度",
        ],
        "summary": "50 组标准球直径平均绝对误差 0.04327 mm（球面 RMSE 0.05348 mm），立方体平均 RMSE 0.07369 mm，大平面板 0.21195 mm。",
        "content": (
            "基于 50 组标准球（B 球校准直径 38.0950 mm）、6 组立方体（18 个拟合面）与 12 组大平面板实测（单位 mm）：\n"
            "1. 标准球（50 组）：平均拟合直径 38.08999 mm（有符号偏差 -0.00501 mm），直径平均绝对误差 0.04327 mm（相对误差 0.11357%，中位 0.04064 mm，范围 0.00334~0.09733 mm）；"
            "球面径向拟合平均 RMSE 0.05348 mm（0.04017~0.06789 mm）。\n"
            "2. 立方体（6 组 18 面）：单面平面平均 RMSE 0.07369 mm（组均值 0.06084~0.08381 mm，P95 均值 0.13407 mm）；"
            "18 组面夹角均值 89.80675°（正交误差均值 0.19325°），每组三面最大正交误差均值 0.32896°（0.29939°~0.35149°）。\n"
            "3. 平面板（12 组）：平面平均 RMSE 0.21195 mm（0.15139~0.26249 mm），P95 均值 0.39706 mm，P99 均值 0.52464 mm，峰谷均值 1.67687 mm。\n"
            "4. 稳定性：两端对称截尾剔极值后各项均值变化均 < 0.7%，球面组间标准差由 0.00560 降至 0.00431 mm。"
        ),
    },
    {
        "id": "sl_cuda_acceleration",
        "title": "Jetson Orin NX CUDA 加速重建路径",
        "category": "性能优化",
        "keywords": [
            "cuda", "gpu", "orin", "jetson", "加速", "reconstruction-backend", "查表",
            "511", "架构87", "cpu等价", "耗时",
        ],
        "summary": "CUDA 加速 T16 相移/格雷解码与连续深度映射，511×511 查表保证与 CPU 数值完全等价，3 组重建提速 20.68%。",
        "content": (
            "1. 运行控制：通过 --pattern-set t16-gc5 --reconstruction-backend auto|cpu|cuda 控制；GUI 默认 auto（Jetson 上自动启用 CUDA，无 GPU 时自动回退 CPU，显式 cuda 无设备报错），输出 [T16 backend] 标识实际路径。\n"
            "2. 加速与等价设计：CUDA 加速 16 帧（及旧 T40 18 帧）相移/格雷解码、饱和、调制/闭合门限与连续深度映射；"
            "先验修正、短缝恢复、深度后处理、点云滤波、ICP 与融合仍保留 CPU 实现。Mono8 差值仅 511×511 组合，GPU 端用约 66 MiB 查表保持 CPU 舍入一致，使 5 组 2,861,735 点实测相/深/点云与位姿完全一致。\n"
            "3. 实测收益（Orin NX sm_87, CUDA 12.6）：三组默认回放中位壁钟耗时由 CPU 16.277 s 降至 CUDA 12.912 s（缩短 20.68%）；"
            "24 组实测重建在 Jetson 原生 CUDA 构建下通过全量 CTest。"
        ),
    },
    {
        "id": "sl_capture_recovery_hardware",
        "title": "相机、DLP3010 投影与转台采集恢复机制",
        "category": "硬件与采集",
        "keywords": [
            "采集", "basler", "pylon", "dlp3010", "cypress", "转台", "串口",
            "重试", "跳过", "capture.skipped", "capture.ready", "超时", "缓冲", "触发",
        ],
        "summary": "先整组接收再写 4096×3000 Mono8 BMP，异常时最多原位重拍 3 次，全部失败则标记 skipped 继续扫描。",
        "content": (
            "1. 硬件栈：Basler Pylon 工业相机（4096×3000 Mono8，SDK 缓冲 20~64 帧）、DLP3010 投影仪（Cypress USB/I2C 序列控制与硬触发）、两自由度转台（串口 8 方位×3 俯仰 75/90/105 蛇形）。\n"
            "2. 整组原子采集：顺序把整组帧收入内存并校验坏帧、SDK 跳帧、Block ID 连续性、时间戳单调性及文件头尺寸，全部通过才移入组目录发布 capture.ready；默认超时单帧等待 100 ms、首帧 5 s、帧间 3 s、整组 30 s。\n"
            "3. 有限原位重试与跳组：每组最多 3 次尝试；第 1 次失败复位投影序列，第 2 次失败重开相机恢复参数；"
            "3 次仍失败在原组号写 capture.skipped，不改后续组号与 capture_schedule.csv 姿态继续采集，记录在 capture_diagnostics.csv 与 pipeline_run.json。"
        ),
    },
    {
        "id": "sl_gui_formats_workflow",
        "title": "桌面 GUI 测量、多格式点云与移动端联动",
        "category": "软件工作流",
        "keywords": [
            "ply", "asc", "xyz", "pcd", "txt", "点云格式", "测量", "平面拟合", "球面拟合",
            "偏差色标", "csv", "扫描伴侣", "scancompanion", "wrap", "快捷键",
        ],
        "summary": "桌面端支持 5 种点云格式与 STL 导入导出、点/面/球拟合及偏差测量，手机端经固定证书 HTTPS 查看与问答。",
        "content": (
            "1. 多格式支持：点云预览、网格化、手动对齐与手机发布均支持 PLY/ASC/XYZ/PCD/TXT（支持 XYZ 与 0~255 RGB，mm 单位；非 PLY 发布时后台转临时 PLY 副本保留原件）；网格导入/导出统一使用 STL。\n"
            "2. 视图与测量：采用 Wrap 交互（中键旋转、Alt+中键平移、Shift+右键/滚轮缩放）；支持单点/距离/三点夹角、框选删点（Ctrl+Z 撤销）、"
            "平面/球面拟合、对称偏差色标及 CSV 导出（界面显示 5 位小数，CSV 存全精度）。\n"
            "3. 端边移动联动：ScanCompanion v0.3 通过固定证书指纹 HTTPS + Bearer Token（端口 8443）轮询 /v1/host-status 分阶段进度、"
            "预览 SCN1 点云/网格并调用 Jetson Qwen3.5-4B；扫描重建期间自动互斥保护（409 host_busy）。"
        ),
    },
    {
        "id": "sl_theory_general_principles",
        "title": "结构光三维重建基础光学与数学原理",
        "category": "基础理论",
        "keywords": [
            "结构光原理", "三角测量", "条纹投影", "fpp", "时间相位展开", "tpu",
            "空间相位展开", "相移法", "psp", "谐波", "非线性", "阴影", "多频外差",
        ],
        "summary": "基于相机-投影仪三角基线测距，N 步相移抑制直流与谐波，时间相位展开独立解出绝对周数适应孤立阶跃目标。",
        "content": (
            "1. 三角测量基线权衡：可将投影仪看作逆向相机，相机像素与投影条纹相位唯一确定交会 3D 点。"
            "基线或条纹频度增大可提升 |dZ/dφ| 深度分辨率，但同时放大阴影遮挡与条纹离焦下降调制度的风险。\n"
            "2. 相移法优势与局限：I_k = A(x,y) + B(x,y)cos(φ + 2πk/N)。至少 3 步可消去环境背景光 A 与表面反照率影响；"
            "4 步相移额外抑制相机/投影仪二阶伽马非线性谐波，但要求测量期间物体与平台保持静止。\n"
            "3. 相位展开对比：空间展开依赖邻域连续性，跨越孤立零件或深阶梯易传播错误；"
            "时间相位展开（如格雷码、多频外差）逐像素独立定级不传播误差，互补格雷码进一步错开半周期边沿解决 1-bit 跳变错码。"
        ),
    },
]

_STOP_WORDS = {
    "的", "了", "和", "与", "或", "是", "在", "有", "为", "中", "对", "把", "被",
    "什么", "怎么", "如何", "为什么", "为何", "请问", "一下", "可以", "能够", "哪些",
    "多少", "这个", "那个", "我们", "你们", "他们", "自己", "当前", "现在", "应该",
    "需要", "如果", "分别", "一些", "一个", "还是", "或者", "另外", "是否", "有关",
    "解释", "说明", "介绍", "告诉", "看看", "帮我", "系统", "扫描", "模型", "问题",
    "情况", "进行", "使用", "设置", "产生", "出现", "导致", "造成", "主要", "部分",
    "地方", "区域", "解决", "全部", "发布", "已经", "列出", "查看", "尺寸", "高度",
    "缩放", "比例", "封闭", "打印", "温度", "喷嘴", "热床", "材料",
}

# Pure model-inspection or generic prompts shouldn't inject scan-pipeline chunks unless
# there is an explicit structured-light / reconstruction domain signal.
_AUTO_RAG_MIN_SCORE = 15.0
_AUTO_RAG_SECONDARY_RATIO = 0.42


def _tokenize_weighted(text: str) -> Counter[str]:
    lowered = text.lower()
    counts: Counter[str] = Counter()

    for raw in re.findall(r"[a-z0-9]+(?:[._+-][a-z0-9]+)*", lowered):
        if raw in _STOP_WORDS:
            continue
        counts[raw] += 2.2
        if any(sep in raw for sep in ("-", "_", ".", "+")):
            for sub in re.split(r"[-_.+]+", raw):
                if len(sub) >= 2 and sub not in _STOP_WORDS:
                    counts[sub] += 1.2

    for run in re.findall(r"[\u4e00-\u9fff]+", lowered):
        n = len(run)
        for i in range(n - 1):
            bg = run[i : i + 2]
            if bg in _STOP_WORDS:
                continue
            counts[bg] += 2.0
        for ch in run:
            if ch in _STOP_WORDS:
                continue
            counts[ch] += 0.25

    return counts


def _build_index():
    indexed = []
    df: Counter[str] = Counter()
    total_len = 0
    for entry in KNOWLEDGE_ENTRIES:
        doc_text = f"{entry['title']}\n{entry['summary']}\n{entry['content']}"
        tf = _tokenize_weighted(doc_text)
        dl = sum(tf.values()) or 1.0
        total_len += dl
        for term in tf:
            df[term] += 1
        indexed.append({
            "entry": entry,
            "tf": tf,
            "dl": dl,
            "keywords": [kw.lower() for kw in entry["keywords"]],
        })
    n_docs = len(indexed) or 1
    avgdl = total_len / n_docs
    idf = {term: math.log(1.0 + (n_docs - freq + 0.5) / (freq + 0.5)) for term, freq in df.items()}
    return indexed, idf, avgdl


_INDEXED_DOCS, _IDF, _AVG_DL = _build_index()


def knowledge_entry_count() -> int:
    return len(KNOWLEDGE_ENTRIES)


def _score_query(query: str) -> list[dict]:
    clean = query.strip()
    if not clean:
        return []
    q_low = clean.lower()
    q_tokens = _tokenize_weighted(clean)
    if not q_tokens:
        return []

    k1 = 1.5
    b = 0.75
    scored = []
    for doc in _INDEXED_DOCS:
        tf = doc["tf"]
        dl = doc["dl"]
        bm25 = 0.0
        for term, q_w in q_tokens.items():
            f = tf.get(term, 0.0)
            if f <= 0.0:
                continue
            idf = _IDF.get(term, 0.2)
            denom = f + k1 * (1.0 - b + b * dl / _AVG_DL)
            bm25 += idf * (f * (k1 + 1.0) / denom) * min(q_w, 3.0)

        kw_bonus = 0.0
        matched_kws = 0
        for kw in doc["keywords"]:
            if kw in q_low:
                matched_kws += 1
                kw_bonus += 2.4 + 0.45 * min(len(kw), 12)
        if matched_kws > 4:
            kw_bonus = kw_bonus * 0.7 + 4.0

        total = bm25 + kw_bonus
        if total <= 0.0:
            continue
        entry = doc["entry"]
        scored.append({
            "id": entry["id"],
            "title": entry["title"],
            "category": entry["category"],
            "summary": entry["summary"],
            "content": entry["content"],
            "score": round(total, 3),
            "_kw_hits": matched_kws,
        })

    scored.sort(key=lambda item: item["score"], reverse=True)
    return scored


def search_knowledge(query: str, top_k: int = 3) -> list[dict]:
    if not isinstance(query, str) or not query.strip():
        return []
    k = max(1, min(int(top_k), 4))
    ranked = _score_query(query)
    if not ranked:
        return []
    top_score = ranked[0]["score"]
    results = []
    for item in ranked:
        if item["score"] < 1.8:
            break
        if len(results) > 0 and item["score"] < top_score * 0.42:
            break
        results.append({
            "id": item["id"],
            "title": item["title"],
            "category": item["category"],
            "summary": item["summary"],
            "content": item["content"],
            "score": item["score"],
        })
        if len(results) >= k:
            break
    return results


def retrieve_for_prompt(prompt: str, max_items: int = 2, max_chars: int = 1100) -> list[dict]:
    if not isinstance(prompt, str) or not prompt.strip():
        return []
    ranked = _score_query(prompt)
    if not ranked:
        return []

    selected = []
    used_chars = 0
    top_score = ranked[0]["score"]
    if ranked[0]["_kw_hits"] == 0 or top_score < _AUTO_RAG_MIN_SCORE:
        return []
    for item in ranked:
        if item["score"] < _AUTO_RAG_MIN_SCORE or item["_kw_hits"] == 0:
            break
        if selected and item["score"] < top_score * _AUTO_RAG_SECONDARY_RATIO:
            break
        block_len = len(item["title"]) + len(item["content"]) + 16
        if selected and used_chars + block_len > max_chars:
            continue
        if not selected and block_len > max_chars:
            # Always allow the top hit within budget by clipping if needed.
            clipped = item["content"][: max(120, max_chars - len(item["title"]) - 16)]
            selected.append({
                "id": item["id"],
                "title": item["title"],
                "category": item["category"],
                "summary": item["summary"],
                "content": clipped,
                "score": item["score"],
            })
            break
        selected.append({
            "id": item["id"],
            "title": item["title"],
            "category": item["category"],
            "summary": item["summary"],
            "content": item["content"],
            "score": item["score"],
        })
        used_chars += block_len
        if len(selected) >= max(1, int(max_items)):
            break
    return selected
