# Scan Companion 协议 v1

传输使用 HTTPS；手机从可信带外渠道导入配对文件，按 DER 叶证书 SHA256 指纹验证服务器身份及证书有效期，不采用信任全部证书的策略。每个请求必须包含 `Authorization: Bearer <token>`。不接受重定向、不把密钥放进 URL。证书/配对/密钥均为本地运行数据。

## 配对文件

UTF-8 JSON，扩展名 `.scanpair`。字段：`version`（1）、`address`（HTTPS origin，无用户名/密码/路径/查询）、`device_id`、`name`、`fingerprint`（64位十六进制）、`token`。文件最大8 KiB。二维码内容为同样JSON。手机在发送模型请求前以 `/v1/device` 再核对设备 ID。

## 只读接口

| 方法与路径 | 返回 |
| --- | --- |
| GET /v1/device | version、device_id、name、可选 capabilities；不包含密钥 |
| GET /v1/host-status | 当前 GUI 主机任务的只读汇总，含 device_id；不返回日志或命令行 |
| GET /v1/models | version、models 数组；仅包含已发布完整快照 |
| GET /v1/models/{id}/parameters | 已发布模型的只读实测几何参数及（对网格）边拓扑统计 |
| GET /v1/models/{id}/files/original | 完整原件字节 |
| GET /v1/models/{id}/files/preview | 有界 SCN1 显示预览 |
| HEAD 同上文件路径 | 文件响应头，不发送正文 |
| GET /v1/ai/status | 本地 AI 模型（如 Jetson Qwen3.5-4B）运行与可用状态 |
| POST /v1/ai/jobs | 提交只读问答任务，返回 202 与 job_id（扫描/重建期间返回 409 互斥拒绝） |
| GET /v1/ai/jobs/{job_id} | 轮询问答任务阶段、回答正文、真实工具调用记录与附带结构化参数 |
| POST /v1/ai/unload | 手动释放本机 AI 模型进程占用内存 |

无写文件、删除模型、原始目录浏览、扫描启动、打印控制或凭据回传接口。未配对401；未知路径404；无效范围416；并发超限503；快照长度异常409。文件 ID 仅24位十六进制，角色仅 original/preview。初版最多8个并行请求处理，单个连接20秒读写超时。

## 模型参数与本地 AI 只读助手（可选能力 model_parameters / ai_assistant）

支持模型参数接口时 `/v1/device` 的 `capabilities` 包含 `model_parameters`；当本机已部署受控 `llama-server` 与模型权重时同时包含 `ai_assistant`。

- `GET /v1/models/{id}/parameters` 返回 `unit: "mm"`、`height_axis: "y"`、`size_xyz_mm`、`bbox_min_mm`、`bbox_max_mm`、`vertices`、`faces`、`file_name`、`file_size_bytes`，以及网格边拓扑结果（`topology_applicable`、`closed_edge_topology`、`boundary_edges`、`nonmanifold_edges`、`inconsistent_winding_edges`、`degenerate_faces`、`signed_volume_mm3`、`volume_cm3`、`self_intersections_checked: false`）。仅作只读检查，不包含自交检测或可打印保证。
- `POST /v1/ai/jobs` 请求体上限 16 KiB，仅接受 `prompt`（1–1000 字符）、可选 24 位 `model_id` 与最多 6 条仅含 `user`/`assistant` 角色的 `history`。服务端在 `host_status.json` 显示主机处于 `running`/`stopping` 时拒绝启动 AI（409 `host_busy`）；同一时刻仅允许 1 个进行中的 AI 任务（409 `ai_busy`）。`llama-server` 仅绑定回环 `127.0.0.1:18888`，空闲 10 分钟后自动卸载，亦可经 `POST /v1/ai/unload` 手动释放。
- 本地 AI 工具白名单仅限 `list_models`、`get_model_parameters`、`get_host_status` 与 `search_knowledge`（检索本机结构光三维重建知识库），严禁改写模型或回传本机路径。
- `GET /v1/ai/jobs/{job_id}` 除原有字段外，可选返回 `knowledge_refs`（命中的结构光知识条目标识列表）。

## 主机进度（可选能力 host_progress / host_progress_stages）

支持本能力时 `/v1/device` 的 `capabilities` 包含 `host_progress`（支持分阶段明细时同时包含 `host_progress_stages`）。`GET/HEAD /v1/host-status` 使用同一 HTTPS 证书指纹与 Bearer 鉴权，响应 `Cache-Control: no-store`。旧主机返回404时客户端提示更新，不影响原有模型下载。

GUI 每秒原子写入同一私有发布目录的 `host_status.json`；接口最多读取8 KiB，验证版本、状态、数值范围和文本长度，只返回白名单。响应包含 `version:1`、`device_id`、`available`。不可用时 `reason` 为 `not_ready`、`stale` 或 `invalid`；心跳超过10秒或明显来自未来视为过期，不能显示为实时状态。

可用时字段为 `task_id`、`task_name`、`state`（idle/running/stopping/completed/stopped/failed）、`stage`（idle/capturing/reconstructing/registering/fusing/cleaning）、`completed_groups`、`total_groups`、`current_group`、`progress_percent`、`elapsed_seconds`、`age_ms`、`detail`、`warning`，以及可选 `stages` 对象。`updated_at_ms` 仅用于本机文件心跳校验。任务 ID 在新任务开始时重置；停止、失败和完成均保留终态及固定耗时，停止请求本身仅表示 stopping。`detail` 只包含受控提示，禁止回传原始日志、参数、文件路径、凭据。

`stages`（支持 `host_progress_stages` 时提供）包含 `capturing`、`reconstructing`、`registering` 三个键，每个键包含 `status`（idle/waiting/running/completed/stopped/failed/not_applicable）、`completed`、`total`、`current`（0..1,000,000，`completed <= total` 且 `current <= total`）及 `percent`（null 或 0..100 整数）。不支持 `stages` 的旧主机仍通过验证，客户端按顶层 `stage` 与计数向后兼容映射。

`progress_percent` 为真实分组完成比例（0～100），仅表示该分组阶段进度；配准、融合、自动清理没有准确比例时为 null，不能伪造全流程百分比。完成为100%，不把停止视为完成。手机只查询已连接设备，每秒轮询，连接切换清空旧值；断线标记上次状态，页面离开或进入后台停止请求。该接口不控制任务，也不涉及打印。

## 模型元数据

包含 id、revision（原文件 SHA256）、name、created（UTC ISO8601）、status（published）、result_type（merged/cleaned/supported/mesh/other）、kind（point_cloud/mesh）、vertices、faces、bounds_mm（最小/最大XYZ）、unit（mm）、coordinates（source）、preview_vertices、files。

files 的 original/preview 各有 name、size、sha256、path；手机仍以固定路由与文件名白名单下载，不采纳任意服务器URL或本机路径。原文件名标准化为 original.ply/original.stl，原始文件内容不变；预览为 preview.scn。服务不把源文件绝对路径写进公开模型清单。

发布不是重建成功判定；操作者显式 `--completed`。源文件复制前后大小/mtime及副本哈希必须一致，再验证可解析性、生成预览/元数据，最后原子发布新目录。相同字节与结果类型得到稳定 ID；未完成暂存目录不出现在清单。

## 续传与完整性

文件响应包含强 `ETag`（引号内SHA256）、Content-Length、Accept-Ranges: bytes。客户端有部分文件时发送单段 `Range: bytes=N-` 和对应 If-Range。匹配则206+Content-Range；不匹配则200整文件重启。单范围以外、后缀范围或超出范围返回416。客户端核对响应ETag、Content-Range、总字节数与最终SHA256，通过后才把 `.part` 变成完整文件。

部分文件目录绑定设备ID、模型ID和revision；不同版本不会共用下载分片。一次完整原件或预览下载通过校验后保存本地记录，后续离线查看不需要设备授权。

## SCN1 二进制预览

所有数字小端：4字节 ASCII `SCN1`，uint32 mode（0点/1展开三角形），uint32 count，随后 count 条记录。每条9个float32：x/y/z（源mm）、r/g/b（0～1）、nx/ny/nz。点法向为零；网格按三角形展开、记录法向由实际三角形计算。mode1的count必须为3的倍数。

预览不重新配准、不平滑、不改变坐标，不声明尺寸准确率。服务完整解析原数据后均匀确定性抽样，完整包围盒保存在模型元数据；预览自身可能没有覆盖包围盒全部极值。Android当前接受最多60万SCN顶点，校验完整文件长度及有限值；网络下载仍先核对文件哈希。

## 后续兼容

需要改变单位、预览布局或接口语义时升协议版本，客户端拒绝不支持版本。iOS可复用此协议，客户端渲染实现单独开发。当前无mDNS、事件流、分页、逐手机授权、云账户、3MF或打印接口。
