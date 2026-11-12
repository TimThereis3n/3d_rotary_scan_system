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
import unittest
from unittest.mock import patch

import scan_service as service
from geometry import inspect_model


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
        models=json.loads(self.request("/v1/models")[2])["models"]
        self.assertEqual(models[0]["id"],self.model["id"])
        self.assertEqual(models[0]["unit"],"mm")
        self.assertNotIn(str(self.source),json.dumps(models))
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


if __name__=="__main__":unittest.main()
