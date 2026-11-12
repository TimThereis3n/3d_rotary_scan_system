# Scan Companion 协议 v1

传输使用 HTTPS；手机从可信带外渠道导入配对文件，按 DER 叶证书 SHA256 指纹验证服务器身份及证书有效期，不采用信任全部证书的策略。每个请求必须包含 `Authorization: Bearer <token>`。不接受重定向、不把密钥放进 URL。证书/配对/密钥均为本地运行数据。

## 配对文件

UTF-8 JSON，扩展名 `.scanpair`。字段：`version`（1）、`address`（HTTPS origin，无用户名/密码/路径/查询）、`device_id`、`name`、`fingerprint`（64位十六进制）、`token`。文件最大8 KiB。二维码内容为同样JSON。手机在发送模型请求前以 `/v1/device` 再核对设备 ID。

## 只读接口

| 方法与路径 | 返回 |
| --- | --- |
| GET /v1/device | version、device_id、name；不包含密钥 |
| GET /v1/models | version、models 数组；仅包含已发布完整快照 |
| GET /v1/models/{id}/files/original | 完整原件字节 |
| GET /v1/models/{id}/files/preview | 有界 SCN1 显示预览 |
| HEAD 同上文件路径 | 文件响应头，不发送正文 |

无写文件、删除模型、原始目录浏览、扫描启动、打印控制或凭据回传接口。未配对401；未知路径404；无效范围416；并发超限503；快照长度异常409。文件 ID 仅24位十六进制，角色仅 original/preview。初版最多8个并行请求处理，单个连接20秒读写超时。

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
