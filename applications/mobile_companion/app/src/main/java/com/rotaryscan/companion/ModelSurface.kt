package com.rotaryscan.companion

import android.content.Context
import android.opengl.GLES20.*
import android.opengl.GLSurfaceView
import android.opengl.Matrix
import android.view.MotionEvent
import android.view.ScaleGestureDetector
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.nio.FloatBuffer
import java.nio.IntBuffer
import javax.microedition.khronos.egl.EGLConfig
import javax.microedition.khronos.opengles.GL10
import kotlin.math.max

class ModelSurface(context: Context) : GLSurfaceView(context), GLSurfaceView.Renderer {
    private var data: FloatBuffer? = null
    private var edgeData: FloatBuffer? = null
    private var indexData: IntBuffer? = null
    private var edgeIndices: IntBuffer? = null
    private var indexCount=0
    private var rawIndices:IntArray?=null
    private var count = 0
    private var mesh = false
    private var program = 0
    private var width = 1
    private var height = 1
    @Volatile var yaw = -22f
    @Volatile var pitch = -12f
    @Volatile var zoom = 1f
    @Volatile var panX = 0f
    @Volatile var panY = 0f
    @Volatile var wireframe = false
    @Volatile var monochrome = false
    private val pointSize = 1f
    @Volatile var axes = true
    @Volatile var heightColor = false
    private var lastX = 0f
    private var lastY = 0f
    private var pointers = 0
    private val scaler = ScaleGestureDetector(context, object : ScaleGestureDetector.SimpleOnScaleGestureListener() {
        override fun onScale(detector: ScaleGestureDetector): Boolean {
            zoom = (zoom * detector.scaleFactor).coerceIn(.2f, 8f); requestRender(); return true
        }
    })
    init { setEGLContextClientVersion(3); setRenderer(this); renderMode = RENDERMODE_WHEN_DIRTY; preserveEGLContextOnPause = true }

    fun setGeometry(geometry: Geometry,onReady:(()->Unit)?=null) {
        queueEvent {
            mesh = geometry.mesh; count = geometry.count
            val centre = FloatArray(3) { (geometry.bounds[it] + geometry.bounds[it+3]) * .5f }
            val extent = max(geometry.dimensions.maxOrNull() ?: 1f, .00001f)
            val normalized = geometry.vertices.copyOf()
            for (i in 0 until count) for (axis in 0..2) normalized[i*9+axis] = (normalized[i*9+axis]-centre[axis])*1.8f/extent
            data = buffer(normalized)
            rawIndices=geometry.indices
            indexCount=geometry.indices?.size ?: 0
            indexData=geometry.indices?.let{intBuffer(it)}
            edgeIndices=null
            // Wireframe buffers are only needed when the user enables them.
            // Building them eagerly doubles the large STL upload work.
            edgeData=null
            post { onReady?.invoke() }
        }
        requestRender()
    }
    fun reset() { yaw=-22f; pitch=-12f; panX=0f; panY=0f; zoom=1f; requestRender() }
    override fun onSurfaceCreated(gl: GL10?, config: EGLConfig?) {
        val vertex = """
            uniform mat4 uMvp; uniform mat4 uModel; uniform float uPoint;
            attribute vec3 aPosition; attribute vec3 aColor; attribute vec3 aNormal;
            varying vec3 vColor; varying vec3 vNormal; varying float vHeight; varying float vDepth;
            void main(){ gl_Position=uMvp*vec4(aPosition,1.0); gl_PointSize=uPoint;
            vColor=aColor; vNormal=mat3(uModel)*aNormal; vHeight=aPosition.y; vDepth=(uModel*vec4(aPosition,1.0)).z; }
        """.trimIndent()
        val fragment = """
            precision mediump float;
            varying vec3 vColor; varying vec3 vNormal; varying float vHeight; varying float vDepth;
            uniform float uMesh; uniform float uMono; uniform float uPointMode; uniform float uHeightColor;
            void main(){ if(uPointMode>0.5 && distance(gl_PointCoord,vec2(0.5))>0.5) discard;
            vec3 base=mix(vColor,vec3(0.47,0.90,0.77),uMono);
            float h=clamp(0.5-vHeight*0.55,0.0,1.0);
            if(uHeightColor>0.5) base=mix(vec3(0.20,0.49,0.85),vec3(0.88,0.85,0.46),h);
            float light=0.45+0.55*clamp(0.5+vDepth*0.6,0.0,1.0);
            if(uMesh>0.5) light=0.38+0.62*abs(dot(normalize(vNormal),normalize(vec3(-0.4,0.7,1.0))));
            gl_FragColor=vec4(base*light,1.0); }
        """.trimIndent()
        program=glCreateProgram()
        glAttachShader(program,shader(GL_VERTEX_SHADER,vertex)); glAttachShader(program,shader(GL_FRAGMENT_SHADER,fragment)); glLinkProgram(program)
        val linked=IntArray(1); glGetProgramiv(program,GL_LINK_STATUS,linked,0); check(linked[0]!=0) { glGetProgramInfoLog(program) }
        glEnable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE); glClearColor(.045f,.085f,.105f,1f)
    }
    override fun onSurfaceChanged(gl: GL10?, width: Int, height: Int) { this.width=width; this.height=max(height,1); glViewport(0,0,width,height) }
    override fun onDrawFrame(gl: GL10?) {
        glClear(GL_COLOR_BUFFER_BIT or GL_DEPTH_BUFFER_BIT)
        val vertices=data ?: return
        glUseProgram(program)
        val projection=FloatArray(16); val view=FloatArray(16); val model=FloatArray(16); val temp=FloatArray(16); val mvp=FloatArray(16)
        Matrix.perspectiveM(projection,0,42f,width.toFloat()/height,.02f,100f)
        Matrix.setLookAtM(view,0,0f,0f,3.5f,0f,0f,0f,0f,1f,0f)
        Matrix.setIdentityM(model,0); Matrix.translateM(model,0,panX,panY,0f); Matrix.scaleM(model,0,zoom,zoom,zoom)
        Matrix.rotateM(model,0,pitch,1f,0f,0f); Matrix.rotateM(model,0,yaw,0f,1f,0f); Matrix.rotateM(model,0,180f,1f,0f,0f)
        Matrix.multiplyMM(temp,0,view,0,model,0); Matrix.multiplyMM(mvp,0,projection,0,temp,0)
        glUniformMatrix4fv(glGetUniformLocation(program,"uMvp"),1,false,mvp,0)
        glUniformMatrix4fv(glGetUniformLocation(program,"uModel"),1,false,model,0)
        glUniform1f(glGetUniformLocation(program,"uPoint"),pointSize)
        glUniform1f(glGetUniformLocation(program,"uMono"),if(monochrome)1f else 0f)
        glUniform1f(glGetUniformLocation(program,"uHeightColor"),if(heightColor)1f else 0f)
        glUniform1f(glGetUniformLocation(program,"uMesh"),if(mesh && !wireframe)1f else 0f)
        glUniform1f(glGetUniformLocation(program,"uPointMode"),if(mesh)0f else 1f)
        if(mesh && indexData!=null) {
            bind(vertices)
            if(wireframe && edgeIndices==null) {
                val ids=rawIndices!!;val edges=IntArray(ids.size*2);var at=0
                val order=intArrayOf(0,1,1,2,2,0)
                for(i in ids.indices step 3)for(vertex in order)edges[at++]=ids[i+vertex]
                edgeIndices=intBuffer(edges)
            }
            val indices=if(wireframe)edgeIndices!! else indexData!!
            indices.position(0);glDrawElements(if(wireframe)GL_LINES else GL_TRIANGLES,if(wireframe)indexCount*2 else indexCount,GL_UNSIGNED_INT,indices)
        } else {
            if(mesh && wireframe && edgeData==null) {
                val edges=ByteBuffer.allocateDirect(count*18*4).order(ByteOrder.nativeOrder()).asFloatBuffer()
                val order=intArrayOf(0,1,1,2,2,0)
                for(i in 0 until count step 3)for(vertex in order)for(axis in 0..8)edges.put(vertices.get((i+vertex)*9+axis))
                edges.position(0);edgeData=edges
            }
            bind(if(mesh && wireframe)edgeData ?: vertices else vertices)
            glDrawArrays(if(mesh) { if(wireframe)GL_LINES else GL_TRIANGLES } else GL_POINTS,0,if(mesh && wireframe)count*2 else count)
        }
        if(axes) {
            glUniform1f(glGetUniformLocation(program,"uMesh"),0f); glUniform1f(glGetUniformLocation(program,"uMono"),0f); glUniform1f(glGetUniformLocation(program,"uPointMode"),0f)
            glUniform1f(glGetUniformLocation(program,"uHeightColor"),0f)
            val origin=-1.04f
            val axis=FloatArray(54)
            for(i in 0..2) for(end in 0..1) {
                val offset=(i*2+end)*9
                for(j in 0..2)axis[offset+j]=origin+if(i==j && end==1).4f else 0f
                axis[offset+3+i]=1f; axis[offset+3+(i+1)%3]=.25f
            }
            glDisable(GL_DEPTH_TEST); bind(buffer(axis)); glLineWidth(2f); glDrawArrays(GL_LINES,0,6); glEnable(GL_DEPTH_TEST)
        }
    }
    private fun bind(buffer:FloatBuffer) {
        for((name,offset) in listOf("aPosition" to 0,"aColor" to 3,"aNormal" to 6)) {
            val location=glGetAttribLocation(program,name); buffer.position(offset)
            glEnableVertexAttribArray(location); glVertexAttribPointer(location,3,GL_FLOAT,false,36,buffer)
        }
    }
    private fun shader(type:Int,source:String):Int {
        val shader=glCreateShader(type); glShaderSource(shader,source); glCompileShader(shader)
        val compiled=IntArray(1); glGetShaderiv(shader,GL_COMPILE_STATUS,compiled,0)
        check(compiled[0]!=0) { glGetShaderInfoLog(shader) }; return shader
    }
    private fun buffer(values:FloatArray):FloatBuffer = ByteBuffer.allocateDirect(values.size*4).order(ByteOrder.nativeOrder()).asFloatBuffer().apply { put(values); position(0) }
    private fun intBuffer(values:IntArray):IntBuffer = ByteBuffer.allocateDirect(values.size*4).order(ByteOrder.nativeOrder()).asIntBuffer().apply{put(values);position(0)}
    override fun onTouchEvent(event: MotionEvent):Boolean {
        scaler.onTouchEvent(event)
        val x=(0 until event.pointerCount).sumOf { event.getX(it).toDouble() }.toFloat()/event.pointerCount
        val y=(0 until event.pointerCount).sumOf { event.getY(it).toDouble() }.toFloat()/event.pointerCount
        if(event.actionMasked==MotionEvent.ACTION_MOVE && pointers==event.pointerCount) {
            if(event.pointerCount==1) { yaw+=(x-lastX)*.35f; pitch=(pitch+(y-lastY)*.35f).coerceIn(-89f,89f) }
            else { panX+=(x-lastX)/width*2.5f; panY-=(y-lastY)/height*2.5f }
            requestRender()
        }
        pointers=if(event.actionMasked==MotionEvent.ACTION_POINTER_UP || event.actionMasked==MotionEvent.ACTION_UP)0 else event.pointerCount
        lastX=x; lastY=y
        if(event.actionMasked==MotionEvent.ACTION_UP)performClick()
        return true
    }
    override fun performClick():Boolean { super.performClick(); return true }
}
