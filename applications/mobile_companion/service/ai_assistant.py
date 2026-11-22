"""Read-only local Qwen3.5-4B Q&A and model parameter orchestration.

Never modifies STL/PLY files, launches scans/reconstructions, or exposes host
filesystem paths. Llama-server stays bound to loopback only.
"""
from __future__ import annotations

from collections import OrderedDict
import json
import os
from pathlib import Path
import re
import secrets
import subprocess
import sys
import threading
import time
from urllib.parse import urlsplit
import urllib.error
import urllib.request

from geometry import model_parameters
from knowledge_base import knowledge_entry_count, retrieve_for_prompt, search_knowledge

MAX_PROMPT_CHARS = 1000
MAX_HISTORY_ITEMS = 6
MAX_HISTORY_CHARS = 1000
MAX_RETAINED_JOBS = 32
MAX_TOOL_ROUNDS = 3


class AiError(Exception):
    def __init__(self, status: int, code: str, message: str):
        super().__init__(message)
        self.status = status
        self.code = code
        self.message = message


def _schema(name: str, description: str, properties: dict, required: list[str]) -> dict:
    return {
        "type": "function",
        "function": {
            "name": name,
            "description": description,
            "parameters": {
                "type": "object",
                "properties": properties,
                "required": required,
                "additionalProperties": False,
            },
        },
    }


TOOLS = [
    _schema(
        "list_models",
        "列出当前主机已发布的全部三维模型摘要（id、名称、类型、点数、面数、尺寸）。",
        {},
        [],
    ),
    _schema(
        "get_model_parameters",
        "读取指定已发布模型的精确几何参数（单位毫米、包围盒尺寸、Y轴高度、点数、面数、文件名与大小）以及三角网格边拓扑检查（是否闭合、边界边、非流形边、体积估算）。",
        {
            "model_id": {"type": "string", "description": "24位十六进制已发布模型 ID"},
            "include_topology": {"type": "boolean", "description": "是否计算网格边拓扑检查，默认 true"},
        },
        ["model_id"],
    ),
    _schema(
        "get_host_status",
        "查询扫描仪主机当前的采集、重建、配准状态与分组进度。",
        {},
        [],
    ),
    _schema(
        "search_knowledge",
        "检索结构光三维重建原理与本机 T16 扫描系统知识库（相移与格雷码解码、光学质量门限、标定映射、CUDA、ICP 配准、平底网格、实测几何精度与故障排查）。",
        {
            "query": {"type": "string", "description": "结构光原理、参数阈值、模型网格、配准或故障排查检索关键词"},
            "top_k": {"type": "integer", "description": "返回条目数量上限（1 到 4），默认 3"},
        },
        ["query"],
    ),
]

BASE_SYSTEM_PROMPT = (
    "你是部署在结构光三维扫描工作站（Jetson）上的结构光三维重建专家与中文模型助手。\n"
    "1. 精通结构光三维重建原理（相移法、互补格雷码时间相位展开、标定映射、互反射/遮挡分析、点云滤波、轴约束 ICP、多视角融合、泊松/平底封底网格）及本机 T16 扫描系统参数与实测指标。\n"
    "2. 回答结构光原理、本机参数阈值、精度数据或扫描异常诊断问题时，优先依据上下文提供的 <domain_knowledge> 或调用 search_knowledge 获取准确知识，不要编造具体数值。\n"
    "3. 涉及具体已发布模型的尺寸、高度（Y 轴，单位 mm）、点数、面数、边拓扑或主机进度时，先调用 list_models / get_model_parameters / get_host_status 获取实测值再回答。\n"
    "4. 诊断或调参类问题优先按「原因分析 → 关键依据/参数 → 实操建议」清晰分点回答，直接、简洁、专业，不附加多余免责声明。"
)


def _validate_loopback_url(raw_url: str) -> str:
    cleaned = raw_url.strip().rstrip("/")
    parsed = urlsplit(cleaned)
    if (
        parsed.scheme != "http"
        or parsed.hostname not in ("127.0.0.1", "localhost")
        or parsed.username
        or parsed.password
        or parsed.path not in ("", "/")
        or parsed.query
        or parsed.fragment
    ):
        raise ValueError("AI server URL must be a loopback http://127.0.0.1 or http://localhost origin")
    return cleaned


class AiAssistant:
    def __init__(
        self,
        store: Path,
        host_status_fn,
        topology_cache: dict,
        ai_root: Path | None = None,
        llm_url: str | None = None,
        model_alias: str | None = None,
        idle_unload_seconds: int | None = None,
        configured_override: bool | None = None,
        start_fn=None,
        stop_fn=None,
        health_fn=None,
    ):
        self.store = Path(store)
        self.host_status_fn = host_status_fn
        self.topology_cache = topology_cache
        default_root = os.environ.get("SCAN_AI_DIR", str(Path.home() / "Applications/stl-ai"))
        self.ai_root = Path(ai_root) if ai_root is not None else Path(default_root)
        self.manage_script = self.ai_root / "jetson_llm_manage.py"
        self.model_path = self.ai_root / "models/Qwen3.5-4B-Q4_K_M.gguf"
        self.server_binary = self.ai_root / "runtime/build/bin/llama-server"
        self.llm_url = _validate_loopback_url(llm_url or os.environ.get("SCAN_AI_URL", "http://127.0.0.1:18888"))
        self.model_alias = model_alias or os.environ.get("SCAN_AI_MODEL_ALIAS", "Jetson-STL-Assistant")
        self.model_display_name = "Qwen3.5-4B (Q4_K_M)"
        if idle_unload_seconds is not None:
            self.idle_unload_seconds = max(0, int(idle_unload_seconds))
        else:
            self.idle_unload_seconds = max(0, int(os.environ.get("SCAN_AI_IDLE_SECONDS", "600")))
        self._configured_override = configured_override
        self._start_fn = start_fn or self._default_start
        self._stop_fn = stop_fn or self._default_stop
        self._health_fn = health_fn or self._default_health
        # Never let a system HTTP_PROXY intercept loopback requests to 127.0.0.1.
        self._opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
        self._lock = threading.Lock()
        self._jobs: OrderedDict[str, dict] = OrderedDict()
        self._active_job_id: str | None = None
        self._starting = False
        self._shutdown = False
        self._idle_timer: threading.Timer | None = None
        self._last_activity = 0.0

    def _clean_env(self) -> dict[str, str]:
        env = dict(os.environ)
        for key in ("http_proxy", "https_proxy", "HTTP_PROXY", "HTTPS_PROXY", "all_proxy", "ALL_PROXY"):
            env.pop(key, None)
        env["no_proxy"] = "127.0.0.1,localhost"
        return env

    def is_configured(self) -> bool:
        if self._configured_override is not None:
            return bool(self._configured_override)
        return self.manage_script.is_file() and self.model_path.is_file() and self.server_binary.is_file()

    def _host_busy(self) -> tuple[bool, str]:
        status = self.host_status_fn(self.store)
        if status.get("available") and status.get("state") in ("running", "stopping"):
            return True, "主机正在执行扫描或重建任务，请等任务结束后再使用 AI 助手"
        return False, ""

    def _default_health(self) -> bool:
        try:
            req = urllib.request.Request(self.llm_url + "/health", method="GET")
            with self._opener.open(req, timeout=1.5) as response:
                data = json.load(response)
            return data.get("status") == "ok"
        except Exception:
            return False

    def _default_start(self) -> None:
        if self._health_fn():
            return
        res = subprocess.run(
            [sys.executable, str(self.manage_script), "start"],
            capture_output=True,
            text=True,
            timeout=200,
            env=self._clean_env(),
        )
        if res.returncode != 0:
            lines = [line.strip() for line in (res.stderr or res.stdout or "").splitlines() if line.strip()]
            message = lines[-1][:200] if lines else "本地模型启动失败"
            raise AiError(503, "model_start_failed", message)

    def _default_stop(self) -> None:
        res = subprocess.run(
            [sys.executable, str(self.manage_script), "stop"],
            capture_output=True,
            text=True,
            timeout=45,
            env=self._clean_env(),
        )
        if res.returncode != 0:
            lines = [line.strip() for line in (res.stderr or res.stdout or "").splitlines() if line.strip()]
            message = lines[-1][:200] if lines else "本地模型停止失败"
            raise AiError(500, "model_stop_failed", message)

    def _cancel_idle_timer_locked(self) -> None:
        if self._idle_timer is not None:
            self._idle_timer.cancel()
            self._idle_timer = None

    def _schedule_idle_unload_locked(self) -> None:
        self._cancel_idle_timer_locked()
        if self._shutdown or self.idle_unload_seconds <= 0:
            return
        timer = threading.Timer(self.idle_unload_seconds, self._on_idle_timeout)
        timer.daemon = True
        self._idle_timer = timer
        timer.start()

    def _on_idle_timeout(self) -> None:
        with self._lock:
            if self._shutdown or self._active_job_id is not None or self._starting:
                return
            if time.monotonic() - self._last_activity < self.idle_unload_seconds - 1:
                return
            self._idle_timer = None
        try:
            if self._health_fn():
                self._stop_fn()
        except Exception:
            pass

    def status(self) -> dict:
        configured = self.is_configured()
        if not configured:
            return {
                "version": 1,
                "available": False,
                "model_name": self.model_display_name,
                "mode": "qa_and_inspect",
                "runtime_state": "unavailable",
                "blocked_reason": "这台主机尚未部署本地 AI 模型或运行时",
                "idle_unload_seconds": self.idle_unload_seconds,
                "active_job_id": None,
                "knowledge_entries": knowledge_entry_count(),
            }
        host_busy, blocked_reason = self._host_busy()
        with self._lock:
            active_job_id = self._active_job_id
            starting = self._starting
        ready = False
        if not host_busy and not starting and active_job_id is None:
            ready = self._health_fn()
        if host_busy:
            runtime_state = "blocked"
        elif starting:
            runtime_state = "starting"
        elif active_job_id is not None:
            runtime_state = "busy"
        elif ready:
            runtime_state = "ready"
        else:
            runtime_state = "stopped"
        return {
            "version": 1,
            "available": not host_busy,
            "model_name": self.model_display_name,
            "mode": "qa_and_inspect",
            "runtime_state": runtime_state,
            "blocked_reason": blocked_reason,
            "idle_unload_seconds": self.idle_unload_seconds,
            "active_job_id": active_job_id,
            "knowledge_entries": knowledge_entry_count(),
        }

    def submit_job(self, prompt, model_id=None, history=None) -> dict:
        if not isinstance(prompt, str):
            raise AiError(400, "invalid_prompt", "请输入文本问题")
        clean_prompt = prompt.strip()
        if not 1 <= len(clean_prompt) <= MAX_PROMPT_CHARS:
            raise AiError(400, "invalid_prompt", f"问题长度需在 1 到 {MAX_PROMPT_CHARS} 个字符之间")

        bound_model_id = None
        if model_id is not None and model_id != "":
            if not isinstance(model_id, str) or not re.fullmatch(r"[a-f0-9]{24}", model_id):
                raise AiError(400, "invalid_model", "模型编号格式无效")
            if not (self.store / "models" / model_id / "model.json").is_file():
                raise AiError(404, "model_not_found", "未找到对应的已发布模型")
            bound_model_id = model_id

        clean_history: list[dict[str, str]] = []
        if history is not None:
            if not isinstance(history, list) or len(history) > MAX_HISTORY_ITEMS:
                raise AiError(400, "invalid_history", f"历史对话最多包含 {MAX_HISTORY_ITEMS} 条记录")
            for item in history:
                if not isinstance(item, dict):
                    raise AiError(400, "invalid_history", "历史对话格式无效")
                role = item.get("role")
                content = item.get("content")
                if role not in ("user", "assistant") or not isinstance(content, str):
                    raise AiError(400, "invalid_history", "历史对话仅支持 user 与 assistant 角色文本")
                trimmed = content.strip()
                if len(trimmed) > MAX_HISTORY_CHARS:
                    raise AiError(400, "invalid_history", "单条历史消息过长")
                if trimmed:
                    clean_history.append({"role": role, "content": trimmed})

        if not self.is_configured():
            raise AiError(503, "ai_unavailable", "这台主机未部署本地 AI 模型")
        host_busy, blocked_reason = self._host_busy()
        if host_busy:
            raise AiError(409, "host_busy", blocked_reason)

        with self._lock:
            if self._active_job_id is not None:
                raise AiError(409, "ai_busy", "上一条 AI 问答仍在处理中，请稍候")
            self._cancel_idle_timer_locked()
            job_id = secrets.token_hex(12)
            now = time.monotonic()
            job = {
                "version": 1,
                "job_id": job_id,
                "status": "running",
                "stage": "starting_model",
                "stage_label": "正在唤醒本地模型…",
                "model_id": bound_model_id,
                "started_monotonic": now,
                "elapsed_seconds": 0,
                "answer": "",
                "error": "",
                "tools_used": [],
                "knowledge_refs": [],
                "parameters": None,
                "timings": None,
            }
            self._jobs[job_id] = job
            while len(self._jobs) > MAX_RETAINED_JOBS:
                evict_id = next(
                    (k for k, v in self._jobs.items() if k != job_id and v["status"] != "running"),
                    None,
                )
                if evict_id is None:
                    break
                self._jobs.pop(evict_id, None)
            self._active_job_id = job_id
            snapshot = self._serialize_job(job)

        worker = threading.Thread(
            target=self._run_job,
            args=(job_id, clean_prompt, bound_model_id, clean_history),
            daemon=True,
        )
        worker.start()
        return snapshot

    def _serialize_job(self, job: dict) -> dict:
        elapsed = (
            job["final_elapsed_seconds"]
            if "final_elapsed_seconds" in job
            else round(max(0.0, time.monotonic() - job["started_monotonic"]), 1)
        )
        return {
            "version": 1,
            "job_id": job["job_id"],
            "status": job["status"],
            "stage": job["stage"],
            "stage_label": job["stage_label"],
            "model_id": job["model_id"],
            "elapsed_seconds": elapsed,
            "answer": job["answer"],
            "error": job["error"],
            "tools_used": list(job["tools_used"]),
            "knowledge_refs": list(job.get("knowledge_refs", [])),
            "parameters": dict(job["parameters"]) if isinstance(job["parameters"], dict) else None,
            "timings": dict(job["timings"]) if isinstance(job["timings"], dict) else None,
        }

    def get_job(self, job_id: str) -> dict | None:
        if not isinstance(job_id, str) or not re.fullmatch(r"[a-f0-9]{24}", job_id):
            return None
        with self._lock:
            job = self._jobs.get(job_id)
            return self._serialize_job(job) if job is not None else None

    def unload(self) -> dict:
        if not self.is_configured():
            raise AiError(503, "ai_unavailable", "这台主机未部署本地 AI 模型")
        with self._lock:
            if self._active_job_id is not None or self._starting:
                raise AiError(409, "ai_busy", "AI 正在处理中，请稍后再卸载模型")
            self._cancel_idle_timer_locked()
        self._stop_fn()
        return {
            "version": 1,
            "runtime_state": "stopped",
            "message": "本地模型已卸载，内存已释放",
        }

    def shutdown(self) -> None:
        with self._lock:
            self._shutdown = True
            self._cancel_idle_timer_locked()

    def _update_job(self, job_id: str, **fields) -> None:
        with self._lock:
            job = self._jobs.get(job_id)
            if job is not None:
                job.update(fields)

    def _record_knowledge_refs(self, job_id: str, ref_ids: list[str]) -> None:
        if not ref_ids:
            return
        with self._lock:
            job = self._jobs.get(job_id)
            if job is None:
                return
            refs = job.setdefault("knowledge_refs", [])
            for ref_id in ref_ids:
                if ref_id and ref_id not in refs:
                    refs.append(ref_id)

    def _list_models_tool(self) -> dict:
        items = []
        for meta_path in self.store.glob("models/[0-9a-f]*/model.json"):
            try:
                meta = json.loads(meta_path.read_text(encoding="utf-8"))
                bounds = meta.get("bounds_mm") or [[0, 0, 0], [0, 0, 0]]
                size_xyz = [round(float(bounds[1][i]) - float(bounds[0][i]), 3) for i in range(3)]
                items.append({
                    "id": meta["id"],
                    "name": meta["name"],
                    "kind": meta["kind"],
                    "result_type": meta.get("result_type", "other"),
                    "vertices": int(meta["vertices"]),
                    "faces": int(meta.get("faces", 0)),
                    "size_xyz_mm": size_xyz,
                    "height_mm": size_xyz[1],
                    "created": meta.get("created", ""),
                })
            except (OSError, ValueError, KeyError, IndexError, TypeError):
                continue
        items.sort(key=lambda item: item["created"], reverse=True)
        return {"count": len(items), "unit": "mm", "height_axis": "y", "models": items}

    def _execute_tool(self, job_id: str, name: str, arguments: dict) -> dict:
        if not isinstance(arguments, dict):
            return {"error": "工具参数必须是 JSON 对象"}
        if name == "list_models":
            if arguments:
                return {"error": "list_models 不接受额外参数"}
            return self._list_models_tool()
        if name == "get_model_parameters":
            model_id = arguments.get("model_id")
            if not isinstance(model_id, str) or not re.fullmatch(r"[a-f0-9]{24}", model_id):
                return {"error": "model_id 必须是有效的 24 位模型 ID"}
            include_topology = arguments.get("include_topology", True)
            if not isinstance(include_topology, bool):
                return {"error": "include_topology 必须是布尔值"}
            if set(arguments) - {"model_id", "include_topology"}:
                return {"error": "存在未定义的参数字段"}
            params = model_parameters(self.store, model_id, include_topology, self.topology_cache)
            self._update_job(job_id, parameters=params)
            return params
        if name == "get_host_status":
            if arguments:
                return {"error": "get_host_status 不接受额外参数"}
            return self.host_status_fn(self.store)
        if name == "search_knowledge":
            query = arguments.get("query")
            if not isinstance(query, str) or not query.strip():
                return {"error": "query 必须是非空检索关键词"}
            clean_query = query.strip()
            if len(clean_query) > 200:
                return {"error": "query 长度不能超过 200 个字符"}
            top_k = arguments.get("top_k", 3)
            if isinstance(top_k, bool) or not isinstance(top_k, int) or not 1 <= top_k <= 4:
                return {"error": "top_k 必须是 1 到 4 的整数"}
            if set(arguments) - {"query", "top_k"}:
                return {"error": "存在未定义的参数字段"}
            entries = search_knowledge(clean_query, top_k=top_k)
            self._record_knowledge_refs(job_id, [entry["id"] for entry in entries])
            return {"count": len(entries), "entries": entries}
        return {"error": f"不支持的工具：{name}"}

    def _chat_completion(self, messages: list[dict]) -> dict:
        body = {
            "model": self.model_alias,
            "messages": messages,
            "tools": TOOLS,
            "temperature": 0.2,
            "max_tokens": 650,
            "stream": False,
            "cache_prompt": False,
            "chat_template_kwargs": {"enable_thinking": False},
        }
        req = urllib.request.Request(
            self.llm_url + "/v1/chat/completions",
            data=json.dumps(body, ensure_ascii=False).encode("utf-8"),
            headers={"Content-Type": "application/json"},
            method="POST",
        )
        try:
            with self._opener.open(req, timeout=180) as response:
                return json.load(response)
        except urllib.error.HTTPError as exc:
            detail = exc.read(512).decode("utf-8", errors="replace")
            raise AiError(502, "llm_http_error", f"本地推理服务返回错误（{exc.code}）：{detail[:120]}") from exc
        except (urllib.error.URLError, TimeoutError, OSError) as exc:
            raise AiError(502, "llm_unreachable", "无法连接到本地推理服务，请稍后重试") from exc

    def _build_messages(
        self,
        prompt: str,
        bound_model_id: str | None,
        history: list[dict[str, str]],
        job_id: str | None = None,
    ) -> list[dict]:
        system_content = BASE_SYSTEM_PROMPT
        auto_hits = retrieve_for_prompt(prompt)
        if auto_hits:
            if job_id is not None:
                self._record_knowledge_refs(job_id, [hit["id"] for hit in auto_hits])
            blocks = [f"【{hit['title']}】\n{hit['content']}" for hit in auto_hits]
            system_content += (
                "\n\n<domain_knowledge>\n"
                "请优先依据以下结构光三维重建与本机系统实测参考作答，准确引用其中的数值、阈值与步骤：\n"
                + "\n\n".join(blocks)
                + "\n</domain_knowledge>"
            )
        if bound_model_id:
            meta_path = self.store / "models" / bound_model_id / "model.json"
            if meta_path.is_file():
                try:
                    meta = json.loads(meta_path.read_text(encoding="utf-8"))
                    system_content += (
                        f"\n当前手机端已选定模型：model_id={bound_model_id}，名称={meta.get('name', '')}，"
                        f"类型={meta.get('kind', '')}。当用户询问当前模型的尺寸、高度、点数、面数或拓扑时，"
                        f"请直接调用 get_model_parameters(model_id=\"{bound_model_id}\")，不要再向用户反问模型名。"
                    )
                except (OSError, ValueError):
                    pass
        messages: list[dict] = [{"role": "system", "content": system_content}]
        messages.extend(history)
        messages.append({"role": "user", "content": prompt})
        return messages

    def _run_job(self, job_id: str, prompt: str, bound_model_id: str | None, history: list[dict[str, str]]) -> None:
        started = time.monotonic()
        tools_used: list[str] = []
        model_ready = False
        try:
            if not self._health_fn():
                host_busy, blocked_reason = self._host_busy()
                if host_busy:
                    raise AiError(409, "host_busy", blocked_reason)
                with self._lock:
                    self._starting = True
                try:
                    self._start_fn()
                finally:
                    with self._lock:
                        self._starting = False
            model_ready = True

            self._update_job(job_id, stage="thinking", stage_label="正在理解需求与生成回答…")
            messages = self._build_messages(prompt, bound_model_id, history, job_id=job_id)
            final_answer = ""
            final_timings = None

            for _round in range(MAX_TOOL_ROUNDS + 1):
                response = self._chat_completion(messages)
                choices = response.get("choices") or []
                if not choices:
                    raise AiError(502, "llm_empty_response", "本地模型未返回有效结果")
                message = choices[0].get("message") or {}
                messages.append(message)
                raw_timings = response.get("timings")
                if isinstance(raw_timings, dict):
                    final_timings = raw_timings

                calls = message.get("tool_calls") or []
                if not calls:
                    final_answer = (message.get("content") or "").strip()
                    break

                if _round >= MAX_TOOL_ROUNDS:
                    raise AiError(502, "tool_round_limit", "模型工具调用轮次超限，未能完成总结")

                round_tools = [str((c.get("function") or {}).get("name") or "") for c in calls]
                if round_tools and all(t == "search_knowledge" for t in round_tools):
                    self._update_job(job_id, stage="searching_knowledge", stage_label="正在检索结构光专业知识库…")
                else:
                    self._update_job(job_id, stage="inspecting_model", stage_label="正在读取模型参数…")
                for idx, call in enumerate(calls):
                    fn_info = call.get("function") or {}
                    fn_name = str(fn_info.get("name") or "")
                    if fn_name and fn_name not in tools_used:
                        tools_used.append(fn_name)
                    raw_args = fn_info.get("arguments", "{}")
                    try:
                        parsed_args = raw_args if isinstance(raw_args, dict) else json.loads(raw_args or "{}")
                        tool_result = self._execute_tool(job_id, fn_name, parsed_args)
                    except (ValueError, KeyError, FileNotFoundError, OSError) as exc:
                        tool_result = {"error": str(exc)}
                    call_id = str(call.get("id") or f"call_{_round}_{idx}")
                    messages.append({
                        "role": "tool",
                        "tool_call_id": call_id,
                        "content": json.dumps(tool_result, ensure_ascii=False),
                    })
                    self._update_job(job_id, tools_used=list(tools_used))
                self._update_job(job_id, stage="thinking", stage_label="正在整理查询结果…")

            with self._lock:
                job = self._jobs.get(job_id)
                has_params = bool(job and job.get("parameters") is not None)
            if not final_answer:
                final_answer = "已读取到模型几何与拓扑参数，详情见下方参数卡片。" if has_params else "模型未生成有效正文，请换个说法重试。"

            elapsed = round(max(0.0, time.monotonic() - started), 1)
            summary_timings = {"elapsed_seconds": elapsed}
            if isinstance(final_timings, dict) and isinstance(final_timings.get("predicted_per_second"), (int, float)):
                summary_timings["generation_tps"] = round(float(final_timings["predicted_per_second"]), 2)

            self._update_job(
                job_id,
                status="completed",
                stage="completed",
                stage_label="回答完成",
                answer=final_answer,
                tools_used=list(tools_used),
                timings=summary_timings,
                final_elapsed_seconds=elapsed,
            )
        except AiError as exc:
            elapsed = round(max(0.0, time.monotonic() - started), 1)
            self._update_job(
                job_id,
                status="failed",
                stage="failed",
                stage_label="处理失败",
                error=exc.message,
                tools_used=list(tools_used),
                final_elapsed_seconds=elapsed,
            )
        except Exception:
            elapsed = round(max(0.0, time.monotonic() - started), 1)
            self._update_job(
                job_id,
                status="failed",
                stage="failed",
                stage_label="处理失败",
                error="AI 处理过程中发生内部错误，请重试",
                tools_used=list(tools_used),
                final_elapsed_seconds=elapsed,
            )
        finally:
            with self._lock:
                self._active_job_id = None
                if model_ready:
                    self._last_activity = time.monotonic()
                    self._schedule_idle_unload_locked()
