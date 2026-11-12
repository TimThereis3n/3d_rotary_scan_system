@file:Suppress("DEPRECATION")
package com.rotaryscan.companion

import android.Manifest
import android.app.Activity
import android.content.Intent
import android.content.pm.PackageManager
import android.graphics.Color
import android.hardware.Camera
import android.os.Bundle
import android.view.*
import android.widget.*
import com.google.zxing.*
import com.google.zxing.common.HybridBinarizer
import java.util.concurrent.Executors
import java.util.concurrent.atomic.AtomicBoolean
import com.rotaryscan.companion.Ui.insets

/** Camera scanning works without Google Play Services, including mainland devices. */
class QrScannerActivity:Activity(),SurfaceHolder.Callback {
    private lateinit var preview:SurfaceView
    private lateinit var status:TextView
    private var camera:Camera?=null
    private val worker=Executors.newSingleThreadExecutor()
    private val decoding=AtomicBoolean(false)
    private var lastFrame=0L
    @Volatile private var completed=false
    private var surfaceReady=false
    override fun onCreate(state:Bundle?) {
        super.onCreate(state)
        val root=Ui.column(this).apply{setBackgroundColor(Ui.ink)}
        val heading=Ui.row(this).apply{setPadding(20,18,20,18)}
        heading.addView(Ui.button(this,"‹ 返回"){finish()});heading.addView(Ui.text(this,"  扫描配对二维码",19f,Color.WHITE,true));root.addView(heading)
        preview=SurfaceView(this).also{it.holder.addCallback(this)}
        root.addView(preview,LinearLayout.LayoutParams(-1,0,1f))
        status=Ui.text(this,"将 Jetson 本地生成的二维码放入取景画面\n也可以返回设备页导入配对文件。",14f,Color.WHITE)
        status.setPadding(24,24,24,40);root.addView(status);setContentView(root);insets(root,true)
        if(checkSelfPermission(Manifest.permission.CAMERA)!=PackageManager.PERMISSION_GRANTED)requestPermissions(arrayOf(Manifest.permission.CAMERA),1)
    }
    override fun surfaceCreated(holder:SurfaceHolder){surfaceReady=true;startCamera()}
    override fun surfaceChanged(holder:SurfaceHolder,format:Int,width:Int,height:Int){}
    override fun surfaceDestroyed(holder:SurfaceHolder){surfaceReady=false;stopCamera()}
    private fun startCamera() {
        if(!surfaceReady || camera!=null || checkSelfPermission(Manifest.permission.CAMERA)!=PackageManager.PERMISSION_GRANTED)return
        try {
            val camera=Camera.open();this.camera=camera
            val parameters=camera.parameters
            parameters.supportedPreviewSizes.filter{it.width in 640..1280}.minByOrNull{kotlin.math.abs(it.width*it.height-640*480)}?.let{parameters.setPreviewSize(it.width,it.height)}
            if(parameters.supportedFocusModes.contains(Camera.Parameters.FOCUS_MODE_CONTINUOUS_PICTURE))parameters.focusMode=Camera.Parameters.FOCUS_MODE_CONTINUOUS_PICTURE
            camera.parameters=parameters
            val info=Camera.CameraInfo();Camera.getCameraInfo(0,info)
            val degrees=when(windowManager.defaultDisplay.rotation){Surface.ROTATION_90->90;Surface.ROTATION_180->180;Surface.ROTATION_270->270;else->0}
            camera.setDisplayOrientation((info.orientation-degrees+360)%360)
            camera.setPreviewDisplay(preview.holder)
            val frameSize=camera.parameters.previewSize
            camera.setPreviewCallback{data,_->
                val now=System.currentTimeMillis()
                if(!completed && now-lastFrame>350 && decoding.compareAndSet(false,true)) {
                    lastFrame=now;val size=frameSize
                    worker.execute{
                        try {
                            val reader=MultiFormatReader().apply{setHints(mapOf(DecodeHintType.POSSIBLE_FORMATS to listOf(BarcodeFormat.QR_CODE),DecodeHintType.CHARACTER_SET to "UTF-8"))}
                            val luminance=PlanarYUVLuminanceSource(data,size.width,size.height,0,0,size.width,size.height,false)
                            val result=reader.decodeWithState(BinaryBitmap(HybridBinarizer(luminance))).text
                            Device.parse(result)
                            completed=true
                            runOnUiThread{setResult(RESULT_OK,Intent().putExtra("pairing",result));finish()}
                        }catch(_:NotFoundException){}catch(_:Exception){runOnUiThread{status.text="识别到的二维码不是有效的工作站配对信息"}}
                        finally{decoding.set(false)}
                    }
                }
            }
            camera.startPreview()
        }catch(_:Exception){stopCamera();status.text="相机暂不可用，请返回并导入 .scanpair 配对文件"}
    }
    private fun stopCamera(){
        val active=camera;camera=null
        try{active?.setPreviewCallback(null);active?.stopPreview()}catch(_:RuntimeException){}
        finally{try{active?.release()}catch(_:RuntimeException){}}
    }
    override fun onRequestPermissionsResult(request:Int,permissions:Array<out String>,results:IntArray){super.onRequestPermissionsResult(request,permissions,results);if(results.firstOrNull()==PackageManager.PERMISSION_GRANTED)startCamera()else status.text="未授予相机权限，仍可使用配对文件或手动连接"}
    override fun onResume(){super.onResume();if(::preview.isInitialized)startCamera()}
    override fun onPause(){stopCamera();super.onPause()}
    override fun onDestroy(){completed=true;worker.shutdown();super.onDestroy()}
}
