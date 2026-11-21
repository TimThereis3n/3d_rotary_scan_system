package com.rotaryscan.companion

import android.content.Context
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import android.util.Base64
import org.json.JSONArray
import org.json.JSONObject
import java.io.*
import java.net.URI
import java.security.KeyStore
import java.security.MessageDigest
import java.security.SecureRandom
import java.security.cert.X509Certificate
import java.util.concurrent.CopyOnWriteArraySet
import java.util.concurrent.Executors
import java.util.concurrent.ScheduledFuture
import java.util.concurrent.TimeUnit
import javax.crypto.Cipher
import javax.crypto.KeyGenerator
import javax.crypto.SecretKey
import javax.crypto.spec.GCMParameterSpec
import javax.net.ssl.*

data class Device(val address: String, val name: String, val id: String, val fingerprint: String, val token: String) {
    fun json() = JSONObject().put("version",1).put("address",address).put("name",name).put("device_id",id).put("fingerprint",fingerprint).put("token",token)
    companion object {
        fun parse(value: String): Device {
            require(value.length <= 8192) { "配对信息过长" }
            val data = JSONObject(value)
            require(data.getInt("version") == 1) { "配对版本不兼容" }
            val uri = URI(data.getString("address"))
            require(uri.scheme == "https" && !uri.host.isNullOrBlank() && uri.userInfo == null && uri.query == null && uri.fragment == null && uri.path in listOf("", "/") && uri.port != 0) { "设备地址必须是 HTTPS 地址" }
            val fingerprint = data.getString("fingerprint").lowercase().replace(":", "")
            require(fingerprint.matches(Regex("[a-f0-9]{64}"))) { "证书指纹应为64位 SHA256" }
            val token = data.getString("token")
            require(token.length in 32..128 && token.matches(Regex("[A-Za-z0-9_-]+"))) { "配对密钥无效" }
            val id = data.getString("device_id")
            require(id.length in 1..128) { "设备编号无效" }
            return Device(uri.toString().trimEnd('/'), data.optString("name", "Jetson 扫描工作站").take(100), id, fingerprint, token)
        }
    }
}

data class Transfer(val key: String, val name: String, val role: String, var done: Long = 0,
                    var total: Long = 0, var status: String = "等待下载", @Volatile var cancelled: Boolean = false,
                    @Volatile var active: Boolean = true)

enum class ConnectionState { NOT_PAIRED, SAVED, CONNECTING, CONNECTED, ERROR }

class ModelRepository private constructor(val context: Context) {
    val executor = Executors.newFixedThreadPool(2)
    private val downloads = Executors.newSingleThreadExecutor()
    private val aiWorker = Executors.newFixedThreadPool(2)
    private val main = Handler(Looper.getMainLooper())
    val listeners = CopyOnWriteArraySet<() -> Unit>()
    val progressListeners = CopyOnWriteArraySet<() -> Unit>()
    private val progressWorker=Executors.newSingleThreadScheduledExecutor()
    private var progressTask:ScheduledFuture<*>?=null
    @Volatile private var progressEpoch=0L
    @Volatile private var progressConnection:HttpsURLConnection?=null
    @Volatile var hostProgressView=HostProgressView()
        private set
    val transfers = CopyOnWriteArraySet<Transfer>()
    @Volatile var remote: List<JSONObject> = emptyList()
    @Volatile var connectionStatus = "尚未连接设备"
    val root = File(context.filesDir, "models").apply { mkdirs() }
    private val settings = context.getSharedPreferences("device", Context.MODE_PRIVATE)
    @Volatile var device: Device? = loadDevice()
        private set
    @Volatile var connectionState = if(device==null)ConnectionState.NOT_PAIRED else ConnectionState.SAVED
        private set

    companion object {
        @Volatile private var instance: ModelRepository? = null
        fun get(context: Context): ModelRepository = instance ?: synchronized(this) {
            instance ?: ModelRepository(context.applicationContext).also { instance = it }
        }
        fun sha256(file: File): String {
            val digest = MessageDigest.getInstance("SHA-256")
            file.inputStream().buffered().use { input -> val bytes=ByteArray(128*1024); while (true) { val n=input.read(bytes); if(n<0)break; digest.update(bytes,0,n) } }
            return digest.digest().joinToString("") { "%02x".format(it) }
        }
        fun safeKey(value: String) = value.matches(Regex("[a-f0-9]{40}"))
    }

    private fun key(): SecretKey {
        val store = KeyStore.getInstance("AndroidKeyStore").apply { load(null) }
        (store.getKey("scan-pairing", null) as? SecretKey)?.let { return it }
        return KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES, "AndroidKeyStore").run {
            init(KeyGenParameterSpec.Builder("scan-pairing", KeyProperties.PURPOSE_ENCRYPT or KeyProperties.PURPOSE_DECRYPT)
                .setBlockModes(KeyProperties.BLOCK_MODE_GCM).setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE).build())
            generateKey()
        }
    }
    private fun loadDevice(): Device? = try {
        settings.getString("sealed", null)?.let { sealed ->
            val bytes=Base64.decode(sealed,Base64.NO_WRAP)
            val cipher=Cipher.getInstance("AES/GCM/NoPadding")
            cipher.init(Cipher.DECRYPT_MODE,key(),GCMParameterSpec(128,bytes.copyOfRange(0,12)))
            Device.parse(String(cipher.doFinal(bytes.copyOfRange(12,bytes.size)),Charsets.UTF_8))
        }
    } catch (_: Exception) { null }

    fun pair(candidate: Device, callback: (String?) -> Unit) {
        stopHostProgress()
        connectionState=ConnectionState.CONNECTING;connectionStatus="正在连接扫描仪…";notifyChange()
        executor.execute {
            try {
                val result = request(candidate,"/v1/device")
                require(result.getInt("version")==1 && result.getString("device_id")==candidate.id) { "设备身份不匹配，请重新生成配对信息" }
                val cipher=Cipher.getInstance("AES/GCM/NoPadding").apply { init(Cipher.ENCRYPT_MODE,key()) }
                val encoded=Base64.encodeToString(cipher.iv+cipher.doFinal(candidate.json().toString().toByteArray(Charsets.UTF_8)),Base64.NO_WRAP)
                check(settings.edit().putString("sealed",encoded).commit()) { "配对信息保存失败" }
                device=candidate; remote=emptyList(); connectionState=ConnectionState.CONNECTED;connectionStatus="已连接"
                main.post { callback(null); notifyChange(); refresh() }
            } catch (e: Exception) { connectionState=ConnectionState.ERROR;connectionStatus=friendly(e);main.post { callback(friendly(e));notifyChange() } }
        }
    }
    fun unpair() {
        stopHostProgress()
        transfers.forEach { it.cancelled=true }
        device=null; remote=emptyList(); connectionState=ConnectionState.NOT_PAIRED;connectionStatus="尚未连接扫描仪"; settings.edit().clear().apply(); notifyChange()
    }
    fun refresh() {
        val selected=device ?: return
        connectionState=ConnectionState.CONNECTING;connectionStatus="正在获取模型…"; notifyChange()
        executor.execute {
            try {
                val data=request(selected,"/v1/models")
                require(data.getInt("version")==1) { "服务版本不兼容" }
                val models=data.getJSONArray("models")
                val items=(0 until models.length()).map { models.getJSONObject(it) }.onEach { validateModel(it) }
                if(device==selected) { remote=items; connectionState=ConnectionState.CONNECTED;connectionStatus="已连接 · ${items.size} 个模型" }
            } catch(e:Exception) { if(device==selected) {connectionState=ConnectionState.ERROR;connectionStatus=friendly(e)} }
            notifyChange()
        }
    }

    @Synchronized fun startHostProgress() {
        stopHostProgress()
        val selected=device
        if(selected==null || connectionState!=ConnectionState.CONNECTED) {
            hostProgressView=HostProgressView(ProgressConnection.NOT_CONNECTED,message="请先连接设备")
            main.post{progressListeners.forEach{it()}};return
        }
        val epoch=progressEpoch
        hostProgressView=HostProgressView();main.post{progressListeners.forEach{it()}}
        progressTask=progressWorker.scheduleWithFixedDelay({
            if(progressEpoch!=epoch || device!=selected)return@scheduleWithFixedDelay
            var channel:HttpsURLConnection?=null
            val next=try {
                channel=connection(selected,"/v1/host-status").apply{connectTimeout=4000;readTimeout=4000}
                progressConnection=channel
                when(val code=channel.responseCode) {
                    404->HostProgressView(ProgressConnection.UNSUPPORTED,message="这台主机尚不支持重建进度，请更新主机程序")
                    200->{
                        val bytes=ByteArrayOutputStream()
                        channel.inputStream.use{input->val buffer=ByteArray(4096);while(true){val n=input.read(buffer);if(n<0)break;bytes.write(buffer,0,n);require(bytes.size()<=16384){"主机进度数据过大"}}}
                        val progress=HostProgress.parse(JSONObject(bytes.toString("UTF-8")),selected.id)
                        HostProgressView(ProgressConnection.ONLINE,progress,receivedAt=SystemClock.elapsedRealtime())
                    }
                    else->throw IOException(if(code==401)"连接已失效，请重新连接设备" else "主机响应失败（$code）")
                }
            } catch(error:Exception) {
                val previous=hostProgressView
                HostProgressView(ProgressConnection.DISCONNECTED,previous.progress,friendly(error),previous.receivedAt)
            } finally {
                channel?.disconnect();if(progressConnection===channel)progressConnection=null
            }
            main.post {
                if(progressEpoch==epoch && device==selected) {
                    hostProgressView=next;progressListeners.forEach{it()}
                    if(next.connection==ProgressConnection.UNSUPPORTED)progressTask?.cancel(false)
                }
            }
        },0,1,TimeUnit.SECONDS)
    }

    @Synchronized fun stopHostProgress() {
        ++progressEpoch;progressTask?.cancel(true);progressTask=null
        progressConnection?.disconnect();progressConnection=null
        hostProgressView=HostProgressView()
        main.post{progressListeners.forEach{it()}}
    }
    private fun validateModel(model: JSONObject) {
        require(model.getString("id").matches(Regex("[a-f0-9]{24}")) && model.getString("revision").matches(Regex("[a-f0-9]{64}"))) { "模型版本信息无效" }
        require(model.getString("status")=="published" && model.getString("unit")=="mm") { "模型未完成或单位不支持" }
        for(role in listOf("original","preview")) {
            val file=model.getJSONObject("files").getJSONObject(role)
            require(file.getLong("size") in 1..536870912L && file.getString("sha256").matches(Regex("[a-f0-9]{64}"))) { "模型文件信息无效" }
            require(file.getString("name").matches(if(role=="preview") Regex("preview\\.scn") else Regex("original\\.(ply|stl)"))) { "文件格式不支持" }
        }
    }
    private fun connection(selected:Device,path:String): HttpsURLConnection {
        val trust=object:X509TrustManager {
            override fun getAcceptedIssuers()=emptyArray<X509Certificate>()
            override fun checkClientTrusted(chain:Array<out X509Certificate>?,auth:String?) { throw java.security.cert.CertificateException("Not a server") }
            override fun checkServerTrusted(chain:Array<out X509Certificate>?,auth:String?) {
                val cert=chain?.firstOrNull() ?: throw java.security.cert.CertificateException("Missing certificate")
                cert.checkValidity()
                val actual=MessageDigest.getInstance("SHA-256").digest(cert.encoded).joinToString(""){"%02x".format(it)}
                if(!MessageDigest.isEqual(actual.toByteArray(),selected.fingerprint.toByteArray())) throw java.security.cert.CertificateException("Device certificate changed")
            }
        }
        val tls=SSLContext.getInstance("TLS").apply { init(null,arrayOf(trust),SecureRandom()) }
        return (java.net.URL(selected.address+path).openConnection() as HttpsURLConnection).apply {
            sslSocketFactory=tls.socketFactory
            // Endpoint identity comes from the out-of-band certificate pin, not a public DNS name.
            hostnameVerifier=HostnameVerifier { _, session ->
                val cert=session.peerCertificates.firstOrNull()
                cert!=null && MessageDigest.getInstance("SHA-256").digest(cert.encoded).joinToString(""){"%02x".format(it)}==selected.fingerprint
            }
            connectTimeout=12000; readTimeout=20000; instanceFollowRedirects=false
            setRequestProperty("Authorization","Bearer ${selected.token}")
            setRequestProperty("Accept-Encoding","identity")
        }
    }
    private fun request(selected:Device,path:String): JSONObject {
        val connection=connection(selected,path)
        try {
            val code=connection.responseCode
            if(code!=200) throw IOException(if(code==401) "配对已失效，请重新配对" else "设备响应失败（$code）")
            val content=ByteArrayOutputStream()
            connection.inputStream.use { input -> val bytes=ByteArray(8192); while(true) { val n=input.read(bytes); if(n<0)break; content.write(bytes,0,n); require(content.size()<=4*1024*1024) { "设备清单过大" } } }
            return JSONObject(content.toString("UTF-8"))
        } finally { connection.disconnect() }
    }
    private fun requestJson(selected:Device,path:String,method:String="GET",body:JSONObject?=null): Pair<Int,JSONObject> {
        val conn=connection(selected,path).apply {
            requestMethod=method; connectTimeout=6000
            readTimeout=if(method=="POST" && path=="/v1/ai/unload") 45000 else 15000
        }
        try {
            if(body!=null) {
                conn.doOutput=true
                conn.setRequestProperty("Content-Type","application/json; charset=utf-8")
                val bytes=body.toString().toByteArray(Charsets.UTF_8)
                conn.setFixedLengthStreamingMode(bytes.size)
                conn.outputStream.use { it.write(bytes) }
            }
            val code=conn.responseCode
            val stream=if(code in 200..299) conn.inputStream else conn.errorStream
            val content=ByteArrayOutputStream()
            stream?.use { input ->
                val bytes=ByteArray(8192)
                while(true) {
                    val n=input.read(bytes); if(n<0) break
                    content.write(bytes,0,n)
                    require(content.size()<=256*1024) { "AI 响应数据过大" }
                }
            }
            val text=content.toString("UTF-8").trim()
            val json=if(text.isEmpty()) JSONObject() else try { JSONObject(text) } catch(_:Exception) { JSONObject() }
            return code to json
        } finally { conn.disconnect() }
    }
    private fun aiErrorText(code:Int,json:JSONObject,notFoundMessage:String): String = when(code) {
        401 -> "配对已失效，请重新配对设备"
        404 -> notFoundMessage
        else -> json.optString("message").takeIf { it.isNotBlank() } ?: "设备响应失败（$code）"
    }
    fun fetchAiStatus(callback:(AiStatus?,String?)->Unit) {
        val selected=device ?: run { main.post { callback(null,"请先连接设备") }; return }
        aiWorker.execute {
            try {
                val (code,json)=requestJson(selected,"/v1/ai/status")
                if(code!=200) throw IOException(aiErrorText(code,json,"这台主机暂不支持本地 AI 助手，请更新主机服务"))
                val status=AiStatus.parse(json,selected.id)
                main.post { callback(status,null) }
            } catch(e:Exception) { main.post { callback(null,friendly(e)) } }
        }
    }
    fun fetchModelParameters(modelId:String,callback:(ModelParameters?,String?)->Unit) {
        val selected=device ?: run { main.post { callback(null,"请先连接设备") }; return }
        if(!modelId.matches(Regex("[a-f0-9]{24}"))) { main.post { callback(null,"模型编号格式无效") }; return }
        aiWorker.execute {
            try {
                val (code,json)=requestJson(selected,"/v1/models/$modelId/parameters")
                if(code!=200) throw IOException(aiErrorText(code,json,"未找到该模型，或主机服务尚未支持参数查询"))
                val params=ModelParameters.parse(json)
                main.post { callback(params,null) }
            } catch(e:Exception) { main.post { callback(null,friendly(e)) } }
        }
    }
    fun submitAiJob(prompt:String,modelId:String?,history:JSONArray,callback:(AiJob?,String?)->Unit) {
        val selected=device ?: run { main.post { callback(null,"请先连接设备") }; return }
        if(!modelId.isNullOrBlank() && !modelId.matches(Regex("[a-f0-9]{24}"))) {
            main.post { callback(null,"绑定的模型编号无效") }; return
        }
        aiWorker.execute {
            try {
                val payload=JSONObject().put("prompt",prompt).put("history",history)
                if(!modelId.isNullOrBlank()) payload.put("model_id",modelId)
                val (code,json)=requestJson(selected,"/v1/ai/jobs","POST",payload)
                if(code !in 200..202) throw IOException(aiErrorText(code,json,"这台主机暂不支持本地 AI 助手，请更新主机服务"))
                val job=AiJob.parse(json,selected.id)
                main.post { callback(job,null) }
            } catch(e:Exception) { main.post { callback(null,friendly(e)) } }
        }
    }
    fun pollAiJob(jobId:String,callback:(AiJob?,String?)->Unit) {
        val selected=device ?: run { main.post { callback(null,"请先连接设备") }; return }
        if(!jobId.matches(Regex("[a-f0-9]{24}"))) { main.post { callback(null,"AI 任务编号无效") }; return }
        aiWorker.execute {
            try {
                val (code,json)=requestJson(selected,"/v1/ai/jobs/$jobId")
                if(code!=200) throw IOException(aiErrorText(code,json,"未找到对应的 AI 对话任务"))
                val job=AiJob.parse(json,selected.id)
                main.post { callback(job,null) }
            } catch(e:Exception) { main.post { callback(null,friendly(e)) } }
        }
    }
    fun unloadAiModel(callback:(String?,String?)->Unit) {
        val selected=device ?: run { main.post { callback(null,"请先连接设备") }; return }
        aiWorker.execute {
            try {
                val (code,json)=requestJson(selected,"/v1/ai/unload","POST",JSONObject())
                if(code!=200) throw IOException(aiErrorText(code,json,"当前主机暂不支持卸载模型"))
                val msg=json.optString("message").ifBlank { "本地模型已卸载，内存已释放" }
                main.post { callback(msg,null) }
            } catch(e:Exception) { main.post { callback(null,friendly(e)) } }
        }
    }
    fun modelKey(model:JSONObject,selected:Device?=device):String = MessageDigest.getInstance("SHA-256")
        .digest(((selected?.id ?: "local")+model.getString("id")+model.getString("revision")).toByteArray()).joinToString(""){"%02x".format(it)}.take(40)

    fun download(model:JSONObject,role:String,callback:(File?,String?)->Unit) {
        val selected=device ?: return callback(null,"请先连接 Jetson")
        if(model.has("device_id") && model.getString("device_id")!=selected.id)return callback(null,"这个模型来自另一台扫描仪，请先连接原扫描仪")
        val key=modelKey(model,selected)
        if(transfers.any { it.key==key && it.role==role && it.active }) return callback(null,"该文件正在下载，请在传输页查看")
        val transfer=Transfer(key,model.optString("name","模型"),role)
        transfers.filter { it.key==key && it.role==role && !it.active }.forEach { transfers.remove(it) }
        transfers.add(transfer); notifyChange()
        downloads.execute {
            try {
                validateModel(model)
                require(role in listOf("preview","original"))
                val folder=File(root,key).apply { mkdirs() }
                val meta=model.getJSONObject("files").getJSONObject(role)
                val target=File(folder,meta.getString("name"))
                val partial=File(folder,target.name+".part")
                val expected=meta.getLong("size"); val hash=meta.getString("sha256")
                transfer.total=expected
                if(target.isFile && target.length()==expected && sha256(target)==hash) {
                    transfer.done=expected
                } else {
                    if(partial.length()>expected) partial.delete()
                    require(folder.usableSpace>expected-partial.length()+8*1024*1024L) { "手机可用存储不足" }
                    var start=partial.length()
                    if(start<expected) {
                        val connection=connection(selected,"/v1/models/${model.getString("id")}/files/$role")
                        try {
                            if(start>0) { connection.setRequestProperty("Range","bytes=$start-"); connection.setRequestProperty("If-Range","\"$hash\"") }
                            val code=connection.responseCode
                            if(code==401) throw IOException("配对已失效，请重新配对")
                            require(code==200 || code==206) { "下载响应失败（$code）" }
                            require(connection.getHeaderField("ETag")=="\"$hash\"") { "文件版本变化，请刷新模型" }
                            if(code==200) start=0
                            else require(connection.getHeaderField("Content-Range")=="bytes $start-${expected-1}/$expected") { "续传范围不匹配" }
                            transfer.done=start; transfer.status="下载中"
                            var lastNotify=0L
                            connection.inputStream.use { input -> FileOutputStream(partial,start>0).use { output ->
                                val bytes=ByteArray(128*1024)
                                while(true) {
                                    if(transfer.cancelled || device!=selected) throw InterruptedIOException("下载已暂停，可稍后续传")
                                    val n=input.read(bytes); if(n<0)break
                                    require(transfer.done+n<=expected) { "下载数据超过声明大小" }
                                    output.write(bytes,0,n); transfer.done+=n
                                    if(System.currentTimeMillis()-lastNotify>200) { notifyChange(); lastNotify=System.currentTimeMillis() }
                                }
                                output.fd.sync()
                            } }
                        } finally { connection.disconnect() }
                    }
                    require(partial.length()==expected) { "连接中断，可重试续传" }
                    transfer.status="校验文件…"; notifyChange()
                    if(sha256(partial)!=hash) { partial.delete(); throw IOException("文件校验失败，请重新下载") }
                    require(partial.renameTo(target)) { "保存文件失败" }
                }
                val saved=JSONObject(model.toString()).put("local_key",key).put("device_name",selected.name).put("device_id",selected.id)
                val old=File(folder,"model.json")
                if(old.isFile) {
                    val previous=JSONObject(old.readText())
                    for(field in listOf("local_name","note")) if(previous.has(field)) saved.put(field,previous.getString(field))
                }
                atomicJson(old,saved)
                // Complete as soon as the persisted file has passed SHA-256.
                // The viewer reuses its parsed geometry for the thumbnail,
                // avoiding a second full mesh read hidden behind this status.
                transfer.status="已完成"; transfer.active=false
                main.post { callback(target,null); notifyChange() }
            } catch(e:Exception) {
                transfer.status=if(transfer.cancelled) "已暂停 · 返回模型可续传" else friendly(e)
                transfer.active=false; main.post { callback(null,friendly(e)); notifyChange() }
            }
        }
    }
    fun library(): List<JSONObject> = root.listFiles()?.mapNotNull { folder ->
        try { File(folder,"model.json").takeIf { it.isFile }?.let { JSONObject(it.readText()) } } catch(_:Exception){ null }
    }?.sortedByDescending { it.optString("created") } ?: emptyList()
    fun file(model:JSONObject,role:String):File? {
        val key=model.optString("local_key",modelKey(model))
        if(!safeKey(key))return null
        val name=model.getJSONObject("files").getJSONObject(role).getString("name")
        if(name !in listOf("original.ply","original.stl","preview.scn"))return null
        return File(File(root,key),name).takeIf { it.isFile }
    }
    fun edit(model:JSONObject,name:String,note:String) {
        val key=model.getString("local_key"); require(safeKey(key))
        atomicJson(File(File(root,key),"model.json"),JSONObject(model.toString()).put("local_name",name.take(100)).put("note",note.take(1000)))
        notifyChange()
    }
    fun delete(model:JSONObject) {
        val key=model.getString("local_key"); require(safeKey(key))
        require(transfers.none { it.key==key && it.active }) { "请先暂停下载" }
        File(root,key).deleteRecursively(); notifyChange()
    }
    fun importFile(input:InputStream,extension:String,name:String,callback:(String?)->Unit) {
        executor.execute {
            val temporary=File(context.cacheDir,"import-${System.nanoTime()}.$extension")
            try {
                require(extension in listOf("ply","stl")) { "请选择 PLY 或 STL" }
                input.use { source -> temporary.outputStream().use { output ->
                    val bytes=ByteArray(128*1024); var total=0L
                    while(true) { val n=source.read(bytes); if(n<0)break; total+=n; require(total<=536870912L) { "文件超过512 MiB" }; require(context.cacheDir.usableSpace>n+8*1024*1024L) { "存储不足" }; output.write(bytes,0,n) }
                } }
                val geometry=GeometryReader.read(temporary)
                val hash=sha256(temporary)
                val key=hash.take(40); val folder=File(root,key).apply { mkdirs() }
                val target=File(folder,"original.$extension")
                if(!target.exists()) require(temporary.renameTo(target)) { "保存导入文件失败" }
                val file=JSONObject().put("name",target.name).put("size",target.length()).put("sha256",hash)
                val model=JSONObject().put("id",hash.take(24)).put("revision",hash).put("name",name)
                    .put("local_key",key).put("device_name","本地导入").put("unit","mm").put("kind",if(geometry.mesh)"mesh" else "point_cloud")
                    .put("vertices",geometry.sourceVertices).put("faces",geometry.sourceFaces).put("created",java.time.Instant.now().toString())
                    .put("bounds_mm",JSONArray().put(JSONArray(geometry.bounds.take(3))).put(JSONArray(geometry.bounds.drop(3))))
                    .put("files",JSONObject().put("original",file).put("preview",JSONObject().put("name","preview.scn")))
                if(!File(folder,"model.json").exists()) atomicJson(File(folder,"model.json"),model)
                ModelThumbnail.write(geometry,folder)
                main.post { callback(null); notifyChange() }
            } catch(e:Exception) { main.post { callback(friendly(e)) } }
            finally { temporary.delete() }
        }
    }
    private fun atomicJson(file:File,value:JSONObject) {
        val temp=File(file.parentFile,file.name+".tmp")
        temp.outputStream().use { it.write(value.toString().toByteArray(Charsets.UTF_8)); it.fd.sync() }
        require(temp.renameTo(file)) { "模型记录保存失败" }
    }
    fun notifyChange() { main.post { listeners.forEach { it() } } }
    private fun friendly(error:Exception):String = when(error) {
        is SSLException -> "设备证书验证失败，请核对配对信息和手机时间"
        is java.net.SocketTimeoutException -> "设备连接超时，请确认同一网络后重试"
        is java.net.ConnectException -> "无法连接设备，请确认地址与发布服务"
        else -> error.message?.take(180) ?: "操作失败，请重试"
    }
}
