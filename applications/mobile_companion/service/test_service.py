"""Integration tests exercise the real TLS service and immutable snapshots."""
import hashlib
import http.client
import json
import os
from pathlib import Path
import shutil
import ssl
import struct
import tempfile
import threading
import time
import unittest
from unittest.mock import patch

import scan_service as service
from ai_assistant import AiAssistant
from geometry import inspect_mesh_topology, inspect_model, model_parameters
from knowledge_base import knowledge_entry_count, retrieve_for_prompt, search_knowledge
from http.server import BaseHTTPRequestHandler, HTTPServer


def binary_stl_bytes(triangles):
    chunks = [b"unit test binary stl".ljust(80, b" "), struct.pack("<I", len(triangles))]
    for a, b, c in triangles:
        chunks.append(struct.pack("<12fH", 0.0, 0.0, 1.0, *a, *b, *c, 0))
    return b"".join(chunks)


def point_cloud(path, count=3):
    with Path(path).open("wb") as stream:
        stream.write(("ply\nformat binary_little_endian 1.0\nelement vertex %d\n"
                      "property float x\nproperty float y\nproperty float z\n"
                      "property uchar red\nproperty uchar green\nproperty uchar blue\nend_header\n" % count).encode())
        for i in range(count):
            stream.write(struct.pack("<fffBBB", i, i*2, -i, 255, 128, 0))


class GeometryTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
    def tearDown(self):
        self.temp.cleanup()
    def test_rgb_ply_preview_units_and_sampling(self):
        source=self.root/"points.ply"; point_cloud(source,17)
        before=service.digest(source)
        meta=inspect_model(source,self.root/"preview.scn",5)
        self.assertEqual(meta["vertices"],17)
        self.assertEqual(meta["bounds_mm"],[[0.,0.,-16.],[16.,32.,0.]])
        preview=(self.root/"preview.scn").read_bytes()
        self.assertEqual(struct.unpack("<4sII",preview[:12]),(b"SCN1",0,5))
        self.assertEqual(struct.unpack("<3f",preview[12:24]),(0.,0.,0.))
        self.assertAlmostEqual(struct.unpack("<3f",preview[24:36])[1],128/255,places=6)
        self.assertEqual(service.digest(source),before)
    def test_ascii_mesh_face_indices(self):
        source=self.root/"mesh.ply"
        source.write_text("ply\nformat ascii 1.0\nelement vertex 3\nproperty float x\nproperty float y\nproperty float z\nelement face 1\nproperty list uchar int vertex_indices\nend_header\n0 0 0\n10 0 0\n0 10 0\n3 0 1 2\n")
        result=inspect_model(source,self.root/"mesh.scn")
        self.assertEqual((result["faces"],result["kind"]),(1,"mesh"))
        source.write_text(source.read_text().replace("3 0 1 2","3 0 1 9"))
        with self.assertRaises(ValueError):inspect_model(source,self.root/"bad.scn")
    def test_big_endian_ply(self):
        source=self.root/"big.ply"
        source.write_bytes(b"ply\nformat binary_big_endian 1.0\nelement vertex 1\nproperty double x\nproperty double y\nproperty double z\nend_header\n"+struct.pack(">ddd",1,2,3))
        result=inspect_model(source,self.root/"big.scn")
        self.assertEqual(result["bounds_mm"],[[1,2,3],[1,2,3]])
    def test_binary_stl_starting_solid(self):
        source=self.root/"binary.stl"
        source.write_bytes(b"solid"+bytes(75)+struct.pack("<I",1)+struct.pack("<12fH",0,0,1,0,0,0,10,0,0,0,10,0,0))
        result=inspect_model(source,self.root/"binary.scn")
        self.assertEqual((result["vertices"],result["faces"]),(3,1))
    def test_ascii_stl(self):
        source=self.root/"ascii.stl"
        source.write_text("solid model\nfacet normal 0 0 1\nouter loop\nvertex 0 0 0\nvertex 10 0 0\nvertex 0 10 0\nendloop\nendfacet\nendsolid model\n")
        self.assertEqual(inspect_model(source,self.root/"ascii.scn")["faces"],1)
    def test_nonfinite_and_truncated_rejected(self):
        source=self.root/"bad.ply";point_cloud(source)
        source.write_bytes(source.read_bytes()[:-2])
        with self.assertRaises(ValueError):inspect_model(source,self.root/"bad.scn")
        source.write_bytes(b"ply\nformat ascii 1.0\nelement vertex 1\nproperty float x\nproperty float y\nproperty float z\nend_header\nnan 0 0\n")
        with self.assertRaises(ValueError):inspect_model(source,self.root/"nan.scn")
    def test_mesh_topology_closed_open_and_point_cloud(self):
        p0,p1,p2,p3=(0.,0.,0.),(10.,0.,0.),(0.,10.,0.),(0.,0.,10.)
        closed=self.root/"tetra.stl"
        closed.write_bytes(binary_stl_bytes([(p0,p2,p1),(p0,p1,p3),(p1,p2,p3),(p2,p0,p3)]))
        topo=inspect_mesh_topology(closed)
        self.assertTrue(topo["topology_applicable"])
        self.assertTrue(topo["closed_edge_topology"])
        self.assertEqual((topo["boundary_edges"],topo["nonmanifold_edges"],topo["inconsistent_winding_edges"]),(0,0,0))
        self.assertFalse(topo["self_intersections_checked"])
        self.assertAlmostEqual(topo["volume_cm3"],0.167,places=2)
        open_mesh=self.root/"open.stl"
        open_mesh.write_bytes(binary_stl_bytes([(p0,p1,p2)]))
        open_topo=inspect_mesh_topology(open_mesh)
        self.assertTrue(open_topo["topology_applicable"])
        self.assertFalse(open_topo["closed_edge_topology"])
        self.assertEqual(open_topo["boundary_edges"],3)
        self.assertFalse(open_topo["self_intersections_checked"])
        store=self.root/"param-store";openssl=os.environ.get("SCAN_OPENSSL") or shutil.which("openssl")
        service.initialize(store,openssl)
        cloud=self.root/"cloud.ply";point_cloud(cloud,12)
        meta=service.publish(store,cloud,"测试点云","merged",True)
        params=model_parameters(store,meta["id"])
        self.assertFalse(params["topology_applicable"])
        self.assertIsNone(params["closed_edge_topology"])
        self.assertEqual(params["vertices"],12)
        self.assertEqual(params["size_xyz_mm"],[11.0,22.0,11.0])
        self.assertEqual(params["height_axis"],"y")
        self.assertEqual(params["height_mm"],22.0)


def progress_value(now):
    return {"version":1,"task_id":"test-task","task_name":"多视角重建","state":"running","stage":"reconstructing",
            "completed_groups":12,"total_groups":24,"current_group":13,"progress_percent":50,"elapsed_seconds":60,
            "updated_at_ms":now,"detail":"","warning":False,
            "stages":{
                "capturing":{"status":"completed","completed":24,"total":24,"current":24,"percent":100},
                "reconstructing":{"status":"running","completed":12,"total":24,"current":13,"percent":50},
                "registering":{"status":"running","completed":3,"total":24,"current":4,"percent":12},
            }}


class HostStatusTests(unittest.TestCase):
    def test_fresh_bounded_summary_and_stale_rejection(self):
        with tempfile.TemporaryDirectory() as folder:
            root=Path(folder);path=root/"host_status.json"
            self.assertEqual(service.host_status(root,50000)["reason"],"not_ready")
            value=progress_value(49000);value["private_path"]="never expose this"
            value["stages"]["capturing"]["secret_path"]="also never expose"
            path.write_text(json.dumps(value),encoding="utf-8")
            result=service.host_status(root,50000)
            self.assertTrue(result["available"]);self.assertEqual(result["progress_percent"],50)
            self.assertNotIn("private_path",result);self.assertEqual(result["age_ms"],1000)
            self.assertNotIn("secret_path",result["stages"]["capturing"])
            self.assertEqual(result["stages"]["reconstructing"]["percent"],50)
            legacy=progress_value(49000);legacy.pop("stages")
            path.write_text(json.dumps(legacy),encoding="utf-8")
            legacy_result=service.host_status(root,50000)
            self.assertTrue(legacy_result["available"]);self.assertNotIn("stages",legacy_result)
            self.assertEqual(service.host_status(root,70000)["reason"],"stale")
            self.assertEqual(service.host_status(root,1000)["reason"],"stale")
    def test_malformed_progress_never_looks_like_idle_or_complete(self):
        with tempfile.TemporaryDirectory() as folder:
            root=Path(folder);path=root/"host_status.json"
            base=progress_value(1000)
            bad_stages_missing=dict(base,stages={"capturing":base["stages"]["capturing"]})
            bad_stages_extra=dict(base,stages={**base["stages"],"fusing":base["stages"]["capturing"]})
            bad_stage_status=dict(base,stages={**base["stages"],"capturing":{**base["stages"]["capturing"],"status":"unknown"}})
            bad_stage_done=dict(base,stages={**base["stages"],"reconstructing":{**base["stages"]["reconstructing"],"completed":25}})
            bad_stage_cur=dict(base,stages={**base["stages"],"registering":{**base["stages"]["registering"],"current":25}})
            bad_stage_pct=dict(base,stages={**base["stages"],"registering":{**base["stages"]["registering"],"percent":101}})
            bad_stage_bool=dict(base,stages={**base["stages"],"capturing":{**base["stages"]["capturing"],"completed":True}})
            cases=[[],None,{},dict(base,completed_groups=25),dict(base,completed_groups=True),
                   dict(base,progress_percent=101),dict(base,task_name="x"*97),dict(base,warning="false"),
                   dict(base,stages=None),bad_stages_missing,bad_stages_extra,bad_stage_status,
                   bad_stage_done,bad_stage_cur,bad_stage_pct,bad_stage_bool]
            for value in cases:
                path.write_text(json.dumps(value),encoding="utf-8")
                with self.subTest(value=type(value).__name__):
                    result=service.host_status(root,1000)
                    self.assertFalse(result["available"]);self.assertEqual(result["state"],"unavailable")
            path.write_bytes(b" "*8193);self.assertEqual(service.host_status(root,1000)["reason"],"invalid")


class ServiceTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp=tempfile.TemporaryDirectory()
        cls.root=Path(cls.temp.name);cls.store=cls.root/"store"
        openssl=os.environ.get("SCAN_OPENSSL") or shutil.which("openssl")
        if not openssl:raise RuntimeError("Set SCAN_OPENSSL to the existing OpenSSL executable")
        cls.config=service.initialize(cls.store,openssl)
        cls.source=cls.root/"source.ply";point_cloud(cls.source,500)
        cls.before=service.digest(cls.source)
        cls.model=service.publish(cls.store,cls.source,"测试模型","merged",True)
        cls.server=service.ModelServer(("127.0.0.1",0),cls.store)
        context=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(cls.store/"cert.pem",cls.store/"key.pem")
        cls.server.socket=context.wrap_socket(cls.server.socket,server_side=True)
        cls.thread=threading.Thread(target=cls.server.serve_forever,daemon=True);cls.thread.start()
    @classmethod
    def tearDownClass(cls):
        cls.server.shutdown();cls.server.server_close();cls.thread.join();cls.temp.cleanup()
    def request(self,path,headers=None,authorized=True,method="GET"):
        connection=http.client.HTTPSConnection("127.0.0.1",self.server.server_port,context=ssl._create_unverified_context(),timeout=4)
        values={"Authorization":"Bearer "+self.config["token"]} if authorized else {}
        values.update(headers or {})
        connection.request(method,path,headers=values)
        result=connection.getresponse();data=result.read();status=result.status;response=dict(result.getheaders());connection.close()
        return status,response,data
    def test_requires_pairing_and_hides_files(self):
        self.assertEqual(self.request("/v1/models",authorized=False)[0],401)
        self.assertEqual(self.request("/../config.json")[0],404)
        self.assertEqual(self.request("/v1/models/%2e%2e/files/original")[0],404)
    def test_device_and_model_contract(self):
        device=json.loads(self.request("/v1/device")[2])
        self.assertEqual(device["device_id"],self.config["device_id"])
        self.assertNotIn("token",device)
        self.assertIn("host_progress",device["capabilities"])
        self.assertIn("host_progress_stages",device["capabilities"])
        models=json.loads(self.request("/v1/models")[2])["models"]
        self.assertEqual(models[0]["id"],self.model["id"])
        self.assertEqual(models[0]["unit"],"mm")
        self.assertNotIn(str(self.source),json.dumps(models))
    def test_authenticated_read_only_host_progress(self):
        self.assertEqual(self.request("/v1/host-status",authorized=False)[0],401)
        path=self.store/"host_status.json"
        try:
            value=progress_value(int(time.time()*1000));value["backend_arguments"]="sensitive"
            service.write_json(path,value)
            code,headers,body=self.request("/v1/host-status")
            result=json.loads(body)
            self.assertEqual(code,200);self.assertEqual(result["device_id"],self.config["device_id"])
            self.assertEqual(result["completed_groups"],12);self.assertNotIn("sensitive",body.decode())
            self.assertEqual(result["stages"]["registering"]["completed"],3)
            self.assertEqual(headers["Cache-Control"],"no-store")
            self.assertEqual(self.request("/v1/host-status",method="HEAD")[2],b"")
            self.assertEqual(self.request("/v1/host-status",method="POST")[0],501)
        finally:
            path.unlink(missing_ok=True)
    def test_ten_downloads_are_exact(self):
        for _ in range(10):
            status,headers,body=self.request(self.model["files"]["original"]["path"])
            self.assertEqual(status,200);self.assertEqual(hashlib.sha256(body).hexdigest(),self.before)
            self.assertEqual(headers["ETag"],'"'+self.before+'"')
    def test_resume_three_offsets_matches_original(self):
        path=self.model["files"]["original"]["path"]
        original=self.source.read_bytes()
        for offset in (1,217,len(original)//2):
            status,headers,tail=self.request(path,{"Range":f"bytes={offset}-","If-Range":'"'+self.before+'"'})
            self.assertEqual(status,206)
            self.assertEqual(original[:offset]+tail,original)
            self.assertEqual(headers["Content-Range"],f"bytes {offset}-{len(original)-1}/{len(original)}")
    def test_stale_if_range_restarts_and_invalid_ranges_rejected(self):
        path=self.model["files"]["original"]["path"]
        self.assertEqual(self.request(path,{"Range":"bytes=10-","If-Range":"old"})[0],200)
        for value in ("bytes=9999999-","bytes=5-2","bytes=-8","bytes=0-1,4-5"):
            self.assertEqual(self.request(path,{"Range":value})[0],416)
    def test_head_and_preview(self):
        status,headers,body=self.request(self.model["files"]["preview"]["path"],method="HEAD")
        self.assertEqual((status,body),(200,b""))
        self.assertEqual(int(headers["Content-Length"]),self.model["files"]["preview"]["size"])
        preview=self.request(self.model["files"]["preview"]["path"])[2]
        self.assertEqual(preview[:4],b"SCN1")
    def test_explicit_completion_and_idempotence(self):
        with self.assertRaises(ValueError):service.publish(self.store,self.source,"not complete","merged")
        again=service.publish(self.store,self.source,"different label","merged",True)
        self.assertEqual(again,self.model)
        self.assertEqual(service.digest(self.source),self.before)
    def test_changing_source_never_publishes(self):
        source=self.root/"changing.ply";point_cloud(source,4)
        original_copy=shutil.copyfile
        def mutate(src,dst):
            original_copy(src,dst)
            with Path(src).open("ab") as stream:stream.write(b"changed")
        before=list((self.store/"models").iterdir())
        with patch.object(service.shutil,"copyfile",side_effect=mutate):
            with self.assertRaises(ValueError):service.publish(self.store,source,"changing","merged",True)
        self.assertEqual(list((self.store/"models").iterdir()),before)
    def test_pairing_pin_and_invalid_origin(self):
        path=service.pairing(self.store,"https://127.0.0.1:8443")
        pair=json.loads(path.read_text(encoding="utf-8"))
        der=ssl.PEM_cert_to_DER_cert((self.store/"cert.pem").read_text())
        self.assertEqual(pair["fingerprint"],hashlib.sha256(der).hexdigest())
        for address in ("http://localhost:8443","https://name:pass@localhost","https://localhost/files","https://localhost?q=1"):
            with self.assertRaises(ValueError):service.pairing(self.store,address)
    def test_revocation_takes_effect_without_restart(self):
        current=json.loads((self.store/"config.json").read_text(encoding="utf-8"))
        changed=dict(current,token="revoked-test-token")
        try:
            service.write_json(self.store/"config.json",changed)
            self.assertEqual(self.request("/v1/models")[0],401)
        finally:service.write_json(self.store/"config.json",current)
    def test_model_parameters_endpoint_and_unconfigured_ai_status(self):
        self.assertEqual(self.request(f"/v1/models/{self.model['id']}/parameters",authorized=False)[0],401)
        self.assertEqual(self.request("/v1/models/"+("0"*24)+"/parameters")[0],404)
        code,_,body=self.request(f"/v1/models/{self.model['id']}/parameters")
        self.assertEqual(code,200)
        params=json.loads(body)
        self.assertEqual(params["id"],self.model["id"])
        self.assertEqual(params["vertices"],500)
        self.assertFalse(params["topology_applicable"])
        self.assertNotIn(str(self.source),body.decode())


class AiAssistantServiceTests(unittest.TestCase):
    def _tls_server(self, store, ai):
        server=service.ModelServer(("127.0.0.1",0),store,ai=ai)
        context=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(store/"cert.pem",store/"key.pem")
        server.socket=context.wrap_socket(server.socket,server_side=True)
        thread=threading.Thread(target=server.serve_forever,daemon=True);thread.start()
        return server,thread

    def _https_json(self, port, token, method, path, body=None, authorized=True):
        connection=http.client.HTTPSConnection("127.0.0.1",port,context=ssl._create_unverified_context(),timeout=5)
        headers={"Authorization":"Bearer "+token} if authorized else {}
        payload=None
        if body is not None:
            payload=json.dumps(body,ensure_ascii=False).encode("utf-8")
            headers["Content-Type"]="application/json"
        connection.request(method,path,body=payload,headers=headers)
        res=connection.getresponse();raw=res.read();status=res.status;connection.close()
        return status,json.loads(raw) if raw else {}

    def test_unconfigured_and_configured_tool_roundtrip_guards_and_unload(self):
        temp=tempfile.TemporaryDirectory();self.addCleanup(temp.cleanup)
        root=Path(temp.name);store=root/"store"
        openssl=os.environ.get("SCAN_OPENSSL") or shutil.which("openssl")
        config=service.initialize(store,openssl)
        p0,p1,p2,p3=(0.,0.,0.),(10.,0.,0.),(0.,10.,0.),(0.,0.,10.)
        mesh_path=root/"tetra.stl"
        mesh_path.write_bytes(binary_stl_bytes([(p0,p2,p1),(p0,p1,p3),(p1,p2,p3),(p2,p0,p3)]))
        mesh_model=service.publish(store,mesh_path,"闭合四面体","mesh",True)

        # 1) Unconfigured AI server hides ai_assistant capability and rejects jobs with 503.
        unconfigured_ai=AiAssistant(store,service.host_status,{},configured_override=False)
        unconfigured_srv,unconfigured_thread=self._tls_server(store,unconfigured_ai)
        try:
            _,dev=self._https_json(unconfigured_srv.server_port,config["token"],"GET","/v1/device")
            self.assertNotIn("ai_assistant",dev["capabilities"])
            self.assertIn("model_parameters",dev["capabilities"])
            code,status=self._https_json(unconfigured_srv.server_port,config["token"],"GET","/v1/ai/status")
            self.assertEqual(code,200);self.assertFalse(status["available"]);self.assertEqual(status["runtime_state"],"unavailable")
            code,err=self._https_json(unconfigured_srv.server_port,config["token"],"POST","/v1/ai/jobs",{"prompt":"尺寸多少？"})
            self.assertEqual(code,503);self.assertEqual(err["error"],"ai_unavailable")
        finally:
            unconfigured_srv.shutdown();unconfigured_srv.server_close();unconfigured_thread.join()

        # 2) Mock loopback OpenAI-compatible LLM server.
        state={"healthy":False,"started":0,"stopped":0,"seen_tool_payload":None,"seen_system":None}
        class MockLlmHandler(BaseHTTPRequestHandler):
            def log_message(self, *_): pass
            def do_GET(self):
                if self.path=="/health":
                    body=json.dumps({"status":"ok"}).encode()
                    self.send_response(200);self.send_header("Content-Type","application/json");self.send_header("Content-Length",str(len(body)));self.end_headers();self.wfile.write(body)
                else:
                    self.send_error(404)
            def do_POST(self):
                length=int(self.headers.get("Content-Length","0"))
                req=json.loads(self.rfile.read(length).decode("utf-8"))
                msgs=req["messages"]
                state["seen_system"]=msgs[0]["content"]
                tool_msgs=[m for m in msgs if m.get("role")=="tool"]
                if not tool_msgs:
                    reply={"choices":[{"message":{"role":"assistant","content":"","tool_calls":[{"id":"call_1","type":"function","function":{"name":"get_model_parameters","arguments":json.dumps({"model_id":mesh_model["id"],"include_topology":True})}}]}}],"timings":{"predicted_per_second":6.25}}
                else:
                    state["seen_tool_payload"]=json.loads(tool_msgs[-1]["content"])
                    reply={"choices":[{"message":{"role":"assistant","content":"模型尺寸为 10.0 x 10.0 x 10.0 mm，边拓扑已封闭（边界边为 0）。"}}],"timings":{"predicted_per_second":6.25}}
                body=json.dumps(reply,ensure_ascii=False).encode("utf-8")
                self.send_response(200);self.send_header("Content-Type","application/json");self.send_header("Content-Length",str(len(body)));self.end_headers();self.wfile.write(body)

        llm=HTTPServer(("127.0.0.1",0),MockLlmHandler)
        llm_thread=threading.Thread(target=llm.serve_forever,daemon=True);llm_thread.start()
        self.addCleanup(lambda:(llm.shutdown(),llm.server_close(),llm_thread.join()))

        def fake_start(): state["started"]+=1;state["healthy"]=True
        def fake_stop(): state["stopped"]+=1;state["healthy"]=False
        def fake_health(): return state["healthy"]

        ai=AiAssistant(store,service.host_status,{},llm_url=f"http://127.0.0.1:{llm.server_port}",
                       idle_unload_seconds=0,configured_override=True,start_fn=fake_start,stop_fn=fake_stop,health_fn=fake_health)
        srv,thread=self._tls_server(store,ai)
        try:
            _,dev=self._https_json(srv.server_port,config["token"],"GET","/v1/device")
            self.assertIn("ai_assistant",dev["capabilities"])
            self.assertEqual(self._https_json(srv.server_port,config["token"],"POST","/v1/ai/jobs",{"prompt":"hi"},authorized=False)[0],401)
            self.assertEqual(self._https_json(srv.server_port,config["token"],"POST","/v1/ai/jobs",{"prompt":"hi","history":[{"role":"system","content":"bypass"}]})[0],400)
            self.assertEqual(self._https_json(srv.server_port,config["token"],"POST","/v1/ai/jobs",{"prompt":"hi","model_id":"0"*24})[0],404)

            code,job=self._https_json(srv.server_port,config["token"],"POST","/v1/ai/jobs",{"prompt":"这个模型尺寸和封闭性如何？","model_id":mesh_model["id"]})
            self.assertEqual(code,202)
            job_id=job["job_id"]
            deadline=time.monotonic()+5
            final=None
            while time.monotonic()<deadline:
                code,polled=self._https_json(srv.server_port,config["token"],"GET",f"/v1/ai/jobs/{job_id}")
                self.assertEqual(code,200)
                if polled["status"]!="running":
                    final=polled;break
                time.sleep(0.05)
            self.assertIsNotNone(final)
            self.assertEqual(final["status"],"completed")
            self.assertEqual(final["tools_used"],["get_model_parameters"])
            self.assertEqual(final["knowledge_refs"],[])
            self.assertTrue(final["parameters"]["closed_edge_topology"])
            self.assertEqual(final["parameters"]["size_xyz_mm"],[10.0,10.0,10.0])
            self.assertIn("已封闭",final["answer"])
            self.assertEqual(state["started"],1)
            self.assertIn(mesh_model["id"],state["seen_system"])
            self.assertTrue(state["seen_tool_payload"]["closed_edge_topology"])

            # Mesh parameter endpoint returns exact geometry + topology too.
            code,mesh_params=self._https_json(srv.server_port,config["token"],"GET",f"/v1/models/{mesh_model['id']}/parameters")
            self.assertEqual(code,200);self.assertTrue(mesh_params["closed_edge_topology"])

            # Busy host scan/reconstruction blocks AI requests cleanly without waking start_fn.
            status_path=store/"host_status.json"
            service.write_json(status_path,progress_value(int(time.time()*1000)))
            try:
                _,st=self._https_json(srv.server_port,config["token"],"GET","/v1/ai/status")
                self.assertEqual(st["runtime_state"],"blocked");self.assertFalse(st["available"])
                code,busy_err=self._https_json(srv.server_port,config["token"],"POST","/v1/ai/jobs",{"prompt":"能查吗"})
                self.assertEqual(code,409);self.assertEqual(busy_err["error"],"host_busy")
                self.assertEqual(state["started"],1)
            finally:
                status_path.unlink(missing_ok=True)

            # Manual unload stops model and reports stopped state.
            code,unload_res=self._https_json(srv.server_port,config["token"],"POST","/v1/ai/unload",{})
            self.assertEqual(code,200);self.assertEqual(unload_res["runtime_state"],"stopped")
            self.assertEqual(state["stopped"],1)
        finally:
            srv.shutdown();srv.server_close();thread.join()

    def test_search_knowledge_tool_and_auto_rag_context(self):
        temp=tempfile.TemporaryDirectory();self.addCleanup(temp.cleanup)
        store=Path(temp.name)/"store"
        openssl=os.environ.get("SCAN_OPENSSL") or shutil.which("openssl")
        config=service.initialize(store,openssl)
        seen={"system":[],"tool_payloads":[]}

        class MockExpertLlm(BaseHTTPRequestHandler):
            def log_message(self, *_): pass
            def do_POST(self):
                length=int(self.headers.get("Content-Length","0"))
                req=json.loads(self.rfile.read(length).decode("utf-8"))
                msgs=req["messages"]
                seen["system"].append(msgs[0]["content"])
                tool_msgs=[m for m in msgs if m.get("role")=="tool"]
                if not tool_msgs:
                    reply={"choices":[{"message":{"role":"assistant","content":"","tool_calls":[{"id":"call_kb_1","type":"function","function":{"name":"search_knowledge","arguments":json.dumps({"query":"CUDA 查表 提速","top_k":2},ensure_ascii=False)}}]}}],"timings":{"predicted_per_second":7.5}}
                else:
                    seen["tool_payloads"].append(json.loads(tool_msgs[-1]["content"]))
                    reply={"choices":[{"message":{"role":"assistant","content":"T16 与 CUDA 路径通过 511x511 查表保持与 CPU 等价。"}}],"timings":{"predicted_per_second":7.5}}
                body=json.dumps(reply,ensure_ascii=False).encode("utf-8")
                self.send_response(200);self.send_header("Content-Type","application/json");self.send_header("Content-Length",str(len(body)));self.end_headers();self.wfile.write(body)

        llm=HTTPServer(("127.0.0.1",0),MockExpertLlm)
        llm_thread=threading.Thread(target=llm.serve_forever,daemon=True);llm_thread.start()
        self.addCleanup(lambda:(llm.shutdown(),llm.server_close(),llm_thread.join()))

        ai=AiAssistant(store,service.host_status,{},llm_url=f"http://127.0.0.1:{llm.server_port}",
                       idle_unload_seconds=0,configured_override=True,start_fn=lambda:None,stop_fn=lambda:None,health_fn=lambda:True)
        # Validate search_knowledge argument guards directly.
        self.assertIn("error",ai._execute_tool("dummy","search_knowledge",{"query":""}))
        self.assertIn("error",ai._execute_tool("dummy","search_knowledge",{"query":"T16","top_k":True}))
        self.assertIn("error",ai._execute_tool("dummy","search_knowledge",{"query":"T16","top_k":9}))
        self.assertIn("error",ai._execute_tool("dummy","search_knowledge",{"query":"T16","extra":1}))

        srv,thread=self._tls_server(store,ai)
        try:
            code,job=self._https_json(srv.server_port,config["token"],"POST","/v1/ai/jobs",{"prompt":"我们系统的 T16 16帧结构光图案顺序和半周期格雷码原理是什么？"})
            self.assertEqual(code,202)
            deadline=time.monotonic()+5
            final=None
            while time.monotonic()<deadline:
                _,polled=self._https_json(srv.server_port,config["token"],"GET",f"/v1/ai/jobs/{job['job_id']}")
                if polled["status"]!="running":
                    final=polled;break
                time.sleep(0.05)
            self.assertIsNotNone(final)
            self.assertEqual(final["status"],"completed")
            self.assertEqual(final["tools_used"],["search_knowledge"])
            self.assertIn("sl_t16_phase_shift_gray",final["knowledge_refs"])
            self.assertIn("sl_cuda_acceleration",final["knowledge_refs"])
            self.assertIn("<domain_knowledge>",seen["system"][0])
            self.assertIn("T16 16帧相移与五位互补格雷码解码",seen["system"][0])
            self.assertGreaterEqual(seen["tool_payloads"][0]["count"],1)
        finally:
            srv.shutdown();srv.server_close();thread.join()


class KnowledgeBaseTests(unittest.TestCase):
    def test_knowledge_entries_and_search_relevance(self):
        self.assertGreaterEqual(knowledge_entry_count(),14)
        cases=[
            ("T16 16帧图案顺序与半周期互补格雷码竖缝","sl_t16_phase_shift_gray"),
            ("眼窝凹腔光滑向前突起互反射","sl_interreflection_occlusion_artifacts"),
            ("20mm整层阶梯错位和大面积空洞光学门限","sl_troubleshooting_playbook"),
            ("标准球立方体平面板实测几何精度指标","sl_accuracy_benchmark"),
            ("无纹理球体立方体 GICP hybrid 验收门限","sl_symmetric_objects_registration"),
            ("底座倾斜 13度 轴向裁切封底重叠面 GUI 网格参数","sl_mesh_flatbase_printing"),
            ("Jetson CUDA 511x511 查表提速","sl_cuda_acceleration"),
            ("采集丢帧重试三次 capture.skipped 跳组","sl_capture_recovery_hardware"),
        ]
        for query,expected_id in cases:
            hits=search_knowledge(query,top_k=3)
            self.assertTrue(hits,f"No hits for {query}")
            self.assertEqual(hits[0]["id"],expected_id,f"Unexpected top hit for {query}: {hits[0]['id']}")

    def test_auto_rag_skips_pure_model_and_generic_prompts(self):
        self.assertEqual(retrieve_for_prompt("这个模型尺寸和封闭性如何？"),[])
        self.assertEqual(retrieve_for_prompt("请列出当前已发布的全部模型"),[])
        self.assertEqual(retrieve_for_prompt("主机现在在扫描吗？"),[])
        self.assertEqual(retrieve_for_prompt("缩放到 45 mm 高度需要缩放百分之多少？"),[])
        self.assertEqual(retrieve_for_prompt("PLA 3D 打印热床和喷嘴温度设多少？"),[])


if __name__=="__main__":unittest.main()
