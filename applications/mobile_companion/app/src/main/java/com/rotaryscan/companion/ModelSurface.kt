package com.rotaryscan.companion

import android.content.Context
import android.opengl.GLES30.*
import android.opengl.GLSurfaceView
import android.opengl.Matrix
import android.view.MotionEvent
import android.view.ScaleGestureDetector
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.nio.FloatBuffer
import java.nio.IntBuffer
import java.util.concurrent.atomic.AtomicBoolean
import javax.microedition.khronos.egl.EGLConfig
import javax.microedition.khronos.opengles.GL10
import kotlin.math.abs
import kotlin.math.max
import kotlin.math.min

enum class ColorMode {
    ORIGINAL,
    HEIGHT_Y,
    HEIGHT_Z,
    SCIENTIFIC_TURBO,
    MONOCHROME
}

enum class MeshStyle {
    SOLID,
    WIREFRAME,
    SOLID_WIREFRAME,
    ZEBRA
}

enum class CompareDisplayMode {
    OVERLAY,
    PRIMARY_ONLY,
    SECONDARY_ONLY
}

class ModelSurface(context: Context) : GLSurfaceView(context), GLSurfaceView.Renderer {

    private class GpuModel(
        var vbo: Int = 0,
        var ibo: Int = 0,
        var edgeIbo: Int = 0,
        var vertexCount: Int = 0,
        var indexCount: Int = 0,
        var edgeIndexCount: Int = 0,
        var mesh: Boolean = false,
        var minY: Float = -0.9f,
        var maxY: Float = 0.9f,
        var minZ: Float = -0.9f,
        var maxZ: Float = 0.9f,
        var rawIndices: IntArray? = null
    ) {
        fun release(deleteGl: Boolean) {
            if (deleteGl) {
                val ids = intArrayOf(vbo, ibo, edgeIbo)
                for (id in ids) {
                    if (id != 0) glDeleteBuffers(1, intArrayOf(id), 0)
                }
            }
            vbo = 0
            ibo = 0
            edgeIbo = 0
            vertexCount = 0
            indexCount = 0
            edgeIndexCount = 0
            rawIndices = null
        }
    }

    private class MeasurementSnapshot(
        val completedLinesMm: FloatArray,
        val completedPointsMm: FloatArray,
        val previewLineMm: FloatArray?,
        val pendingStartMm: FloatArray?,
        val activePreviewMm: FloatArray?
    ) {
        val hasAny: Boolean
            get() = completedLinesMm.isNotEmpty() ||
                completedPointsMm.isNotEmpty() ||
                previewLineMm != null ||
                pendingStartMm != null ||
                activePreviewMm != null
    }

    // Programs & cached uniform locations
    private var geometryProgram = 0
    private var uGeomMvp = -1
    private var uGeomModelView = -1
    private var uGeomPointSize = -1
    private var uGeomRenderMode = -1
    private var uGeomColorMode = -1
    private var uGeomMinY = -1
    private var uGeomMaxY = -1
    private var uGeomMinZ = -1
    private var uGeomMaxZ = -1
    private var uGeomClipEnabled = -1
    private var uGeomClipAxis = -1
    private var uGeomClipPlane = -1
    private var uGeomClipInvert = -1
    private var uGeomOverrideTint = -1
    private var uGeomTintColor = -1
    private var uGeomTintAmount = -1
    private var uGeomAlpha = -1

    private var edlProgram = 0
    private var uEdlColorTex = -1
    private var uEdlDepthTex = -1
    private var uEdlTexelSize = -1
    private var uEdlNear = -1
    private var uEdlFar = -1
    private var uEdlStrength = -1
    private var uEdlRadius = -1

    private var overlayProgram = 0
    private var uOvMvp = -1
    private var uOvPointSize = -1
    private var uOvColor = -1
    private var uOvRoundPoint = -1

    // EDL offscreen framebuffer
    private var fboId = 0
    private var fboColorTex = 0
    private var fboDepthTex = 0
    private var fboWidth = 0
    private var fboHeight = 0
    private var fboReady = false

    // CPU-retained source data (survives EGL context loss and supports shared-mm comparison)
    @Volatile private var primarySource: Geometry? = null
    @Volatile private var secondarySource: Geometry? = null
    @Volatile private var defectReport: MeshHealthReport? = null
    @Volatile private var activeBoundsArr: FloatArray? = null
    @Volatile private var activeNormObj: TransformNorm? = null

    // GPU models (GL thread only)
    private var primaryGpu: GpuModel? = null
    private var secondaryGpu: GpuModel? = null

    // Defect overlay VBOs (GL thread only)
    private var boundaryVbo = 0
    private var boundaryVertexCount = 0
    private var nonManifoldVbo = 0
    private var nonManifoldVertexCount = 0

    // Reusable dynamic overlay VBOs (GL thread only)
    private var axisVbo = 0
    private var clipFrameVbo = 0
    private var dynamicOverlayVbo = 0

    // Cached matrices & viewport for picking and 2D label projection
    @Volatile private var cachedMvp: FloatArray? = null
    private var lastNotifiedMvp = FloatArray(16)
    private var hasNotifiedMvp = false
    private val transformNotifyPending = AtomicBoolean(false)

    // Preallocated scratch matrices (GL thread only)
    private val projectionMat = FloatArray(16)
    private val viewMat = FloatArray(16)
    private val modelMat = FloatArray(16)
    private val modelViewMat = FloatArray(16)
    private val mvpMat = FloatArray(16)
    private val clipFrameVerts = FloatArray(12)

    @Volatile private var viewportW = 1
    @Volatile private var viewportH = 1

    // Measurement snapshot (immutable swap from UI thread to GL thread)
    @Volatile private var measurementSnapshot: MeasurementSnapshot? = null

    // Backward-compatible public camera properties
    @Volatile var yaw: Float = -22f
    @Volatile var pitch: Float = -12f
    @Volatile var zoom: Float = 1f
    @Volatile var panX: Float = 0f
    @Volatile var panY: Float = 0f

    // New public rendering controls
    @Volatile var colorMode: ColorMode = ColorMode.ORIGINAL
    @Volatile var meshStyle: MeshStyle = MeshStyle.SOLID
    @Volatile var edlEnabled: Boolean = true
    @Volatile var edlStrength: Float = 1.4f
    @Volatile var edlRadius: Float = 1.5f
    @Volatile var pointSizePx: Float = 3.5f
    @Volatile var clipState: ClipState = ClipState()
    @Volatile var showDefects: Boolean = true
    @Volatile var compareMode: CompareDisplayMode = CompareDisplayMode.OVERLAY
    @Volatile var compareAlpha: Float = 0.55f
    @Volatile var compareDistinctColors: Boolean = true
    @Volatile var measureMode: Boolean = false
    @Volatile var axes: Boolean = true

    // Backward-compatible synced properties
    var wireframe: Boolean
        get() = meshStyle == MeshStyle.WIREFRAME
        set(value) {
            meshStyle = if (value) MeshStyle.WIREFRAME else MeshStyle.SOLID
        }

    var monochrome: Boolean
        get() = colorMode == ColorMode.MONOCHROME
        set(value) {
            colorMode = if (value) {
                ColorMode.MONOCHROME
            } else if (colorMode == ColorMode.MONOCHROME) {
                ColorMode.ORIGINAL
            } else {
                colorMode
            }
        }

    var heightColor: Boolean
        get() = colorMode == ColorMode.HEIGHT_Y || colorMode == ColorMode.HEIGHT_Z
        set(value) {
            colorMode = if (value) {
                ColorMode.HEIGHT_Y
            } else if (colorMode == ColorMode.HEIGHT_Y || colorMode == ColorMode.HEIGHT_Z) {
                ColorMode.ORIGINAL
            } else {
                colorMode
            }
        }

    // Callbacks
    var onMeasureDrag: ((touchX: Float, touchY: Float, hit: PickHit?) -> Unit)? = null
    var onMeasureCommit: ((hit: PickHit?) -> Unit)? = null
    var onViewTransformChanged: (() -> Unit)? = null

    // Touch gesture tracking
    private var lastX = 0f
    private var lastY = 0f
    private var pointers = 0
    private var inMeasureDrag = false
    private var lastMeasureHit: PickHit? = null

    private val scaler = ScaleGestureDetector(
        context,
        object : ScaleGestureDetector.SimpleOnScaleGestureListener() {
            override fun onScale(detector: ScaleGestureDetector): Boolean {
                zoom = (zoom * detector.scaleFactor).coerceIn(0.2f, 8f)
                requestRender()
                return true
            }
        }
    )

    init {
        setEGLContextClientVersion(3)
        setRenderer(this)
        renderMode = RENDERMODE_WHEN_DIRTY
        preserveEGLContextOnPause = true
    }

    // ---- Public API ----

    fun setGeometry(geometry: Geometry, onReady: (() -> Unit)? = null) {
        queueEvent {
            val isNewPrimary = primarySource !== geometry
            primarySource = geometry
            if (isNewPrimary) {
                defectReport = null
                releaseDefectBuffers(deleteGl = geometryProgram != 0)
            }
            recomputeNormalizationAndUploadAll()
            post { onReady?.invoke() }
        }
        requestRender()
    }

    fun setComparisonGeometry(secondary: Geometry?, onReady: (() -> Unit)? = null) {
        queueEvent {
            secondarySource = secondary
            recomputeNormalizationAndUploadAll()
            post {
                onReady?.invoke()
                onViewTransformChanged?.invoke()
            }
        }
        requestRender()
    }

    fun setDefectOverlay(report: MeshHealthReport?) {
        queueEvent {
            defectReport = report
            uploadDefectBuffers()
        }
        requestRender()
    }

    fun setMeasurements(
        records: List<MeasurementRecord>,
        pendingStartMm: FloatArray?,
        activePreviewMm: FloatArray?
    ) {
        val lines = FloatArray(records.size * 6)
        val points = FloatArray(records.size * 6)
        for (i in records.indices) {
            val r = records[i]
            val o = i * 6
            if (r.p1Mm.size >= 3 && r.p2Mm.size >= 3) {
                lines[o] = r.p1Mm[0]; lines[o + 1] = r.p1Mm[1]; lines[o + 2] = r.p1Mm[2]
                lines[o + 3] = r.p2Mm[0]; lines[o + 4] = r.p2Mm[1]; lines[o + 5] = r.p2Mm[2]
                points[o] = r.p1Mm[0]; points[o + 1] = r.p1Mm[1]; points[o + 2] = r.p1Mm[2]
                points[o + 3] = r.p2Mm[0]; points[o + 4] = r.p2Mm[1]; points[o + 5] = r.p2Mm[2]
            }
        }
        val pendingCopy = pendingStartMm?.takeIf { it.size >= 3 }?.let { floatArrayOf(it[0], it[1], it[2]) }
        val previewCopy = activePreviewMm?.takeIf { it.size >= 3 }?.let { floatArrayOf(it[0], it[1], it[2]) }
        val previewLine = if (pendingCopy != null && previewCopy != null) {
            floatArrayOf(
                pendingCopy[0], pendingCopy[1], pendingCopy[2],
                previewCopy[0], previewCopy[1], previewCopy[2]
            )
        } else {
            null
        }
        measurementSnapshot = MeasurementSnapshot(
            completedLinesMm = lines,
            completedPointsMm = points,
            previewLineMm = previewLine,
            pendingStartMm = pendingCopy,
            activePreviewMm = previewCopy
        )
        requestRender()
    }

    fun projectMmToScreen(mm: FloatArray): FloatArray? {
        if (mm.size < 3) return null
        val norm = activeNormObj ?: return null
        val mvp = cachedMvp ?: return null
        val w = viewportW
        val h = viewportH
        if (w <= 0 || h <= 0) return null
        val n = norm.toNormalized(mm[0], mm[1], mm[2])
        val projected = ModelPicker.projectNormalizedToScreen(n[0], n[1], n[2], mvp, w, h) ?: return null
        return if (projected.size >= 2) floatArrayOf(projected[0], projected[1]) else null
    }

    fun activeBounds(): FloatArray? = activeBoundsArr?.copyOf()

    fun activeTransformNorm(): TransformNorm? = activeNormObj

    fun reset() {
        yaw = -22f
        pitch = -12f
        panX = 0f
        panY = 0f
        zoom = 1f
        requestRender()
    }

    fun setViewPreset(preset: String) {
        when (preset.lowercase()) {
            "front" -> {
                yaw = 0f
                pitch = 0f
                panX = 0f
                panY = 0f
                zoom = 1f
            }
            "side" -> {
                yaw = 90f
                pitch = 0f
                panX = 0f
                panY = 0f
                zoom = 1f
            }
            "top" -> {
                yaw = 0f
                pitch = 89f
                panX = 0f
                panY = 0f
                zoom = 1f
            }
            else -> {
                reset()
                return
            }
        }
        requestRender()
    }

    // ---- GLSurfaceView.Renderer ----

    override fun onSurfaceCreated(gl: GL10?, config: EGLConfig?) {
        // EGL context was freshly created (or recreated after loss): drop stale handle IDs without deleting.
        primaryGpu?.release(deleteGl = false)
        primaryGpu = null
        secondaryGpu?.release(deleteGl = false)
        secondaryGpu = null
        boundaryVbo = 0
        boundaryVertexCount = 0
        nonManifoldVbo = 0
        nonManifoldVertexCount = 0
        axisVbo = 0
        clipFrameVbo = 0
        dynamicOverlayVbo = 0
        fboId = 0
        fboColorTex = 0
        fboDepthTex = 0
        fboWidth = 0
        fboHeight = 0
        fboReady = false
        hasNotifiedMvp = false

        compileAllPrograms()
        uploadAxisBuffer()

        glEnable(GL_DEPTH_TEST)
        glDisable(GL_CULL_FACE)
        glClearColor(0.045f, 0.085f, 0.105f, 1f)

        // Re-upload retained CPU geometry if recovering from context loss
        if (primarySource != null) {
            recomputeNormalizationAndUploadAll()
        }
    }

    override fun onSurfaceChanged(gl: GL10?, width: Int, height: Int) {
        val safeW = max(width, 1)
        val safeH = max(height, 1)
        viewportW = safeW
        viewportH = safeH
        glViewport(0, 0, safeW, safeH)
        ensureEdlFramebuffer(safeW, safeH)
    }

    override fun onDrawFrame(gl: GL10?) {
        val w = viewportW
        val h = viewportH
        if (w <= 0 || h <= 0) return

        val pGpu = primaryGpu
        val sGpu = secondaryGpu
        if (pGpu == null && sGpu == null) {
            glBindFramebuffer(GL_FRAMEBUFFER, 0)
            glViewport(0, 0, w, h)
            glDepthMask(true)
            glClear(GL_COLOR_BUFFER_BIT or GL_DEPTH_BUFFER_BIT)
            return
        }

        // Update camera matrices (identical convention to previous versions for test & picker parity)
        val aspect = w.toFloat() / h.toFloat()
        Matrix.perspectiveM(projectionMat, 0, 42f, aspect, NEAR_PLANE, FAR_PLANE)
        Matrix.setLookAtM(viewMat, 0, 0f, 0f, 3.5f, 0f, 0f, 0f, 0f, 1f, 0f)
        Matrix.setIdentityM(modelMat, 0)
        Matrix.translateM(modelMat, 0, panX, panY, 0f)
        Matrix.scaleM(modelMat, 0, zoom, zoom, zoom)
        Matrix.rotateM(modelMat, 0, pitch, 1f, 0f, 0f)
        Matrix.rotateM(modelMat, 0, yaw, 0f, 1f, 0f)
        Matrix.rotateM(modelMat, 0, 180f, 1f, 0f, 0f)
        Matrix.multiplyMM(modelViewMat, 0, viewMat, 0, modelMat, 0)
        Matrix.multiplyMM(mvpMat, 0, projectionMat, 0, modelViewMat, 0)

        cachedMvp = mvpMat.copyOf()
        maybeNotifyViewTransformChanged()

        val mode = compareMode
        val drawPrimary = pGpu != null && (sGpu == null || mode != CompareDisplayMode.SECONDARY_ONLY)
        val drawSecondary = sGpu != null && mode != CompareDisplayMode.PRIMARY_ONLY

        val hasVisiblePointCloud = (drawPrimary && pGpu != null && !pGpu.mesh) ||
            (drawSecondary && sGpu != null && !sGpu.mesh)
        val useEdl = edlEnabled && fboReady && edlProgram != 0 && hasVisiblePointCloud

        if (useEdl) {
            // Pass 1: Render scene into offscreen RGBA8 + DEPTH24 FBO
            glBindFramebuffer(GL_FRAMEBUFFER, fboId)
            glViewport(0, 0, fboWidth, fboHeight)
            glEnable(GL_DEPTH_TEST)
            glDepthMask(true)
            glDisable(GL_BLEND)
            glClear(GL_COLOR_BUFFER_BIT or GL_DEPTH_BUFFER_BIT)

            renderSceneModels(pGpu, sGpu, drawPrimary, drawSecondary, mode)

            // Pass 2: Fullscreen Eye-Dome Lighting composite onto default framebuffer
            glBindFramebuffer(GL_FRAMEBUFFER, 0)
            glViewport(0, 0, w, h)
            glDisable(GL_DEPTH_TEST)
            glDepthMask(false)
            glDisable(GL_BLEND)
            glClear(GL_COLOR_BUFFER_BIT or GL_DEPTH_BUFFER_BIT)

            glUseProgram(edlProgram)
            glActiveTexture(GL_TEXTURE0)
            glBindTexture(GL_TEXTURE_2D, fboColorTex)
            glUniform1i(uEdlColorTex, 0)

            glActiveTexture(GL_TEXTURE1)
            glBindTexture(GL_TEXTURE_2D, fboDepthTex)
            glUniform1i(uEdlDepthTex, 1)

            glUniform2f(uEdlTexelSize, 1f / max(fboWidth, 1).toFloat(), 1f / max(fboHeight, 1).toFloat())
            glUniform1f(uEdlNear, NEAR_PLANE)
            glUniform1f(uEdlFar, FAR_PLANE)
            glUniform1f(uEdlStrength, edlStrength.coerceIn(0f, 4f))
            glUniform1f(uEdlRadius, edlRadius.coerceIn(0.5f, 4f))

            glDrawArrays(GL_TRIANGLES, 0, 3)

            glActiveTexture(GL_TEXTURE1)
            glBindTexture(GL_TEXTURE_2D, 0)
            glActiveTexture(GL_TEXTURE0)
            glBindTexture(GL_TEXTURE_2D, 0)
            glDepthMask(true)
            glEnable(GL_DEPTH_TEST)
        } else {
            glBindFramebuffer(GL_FRAMEBUFFER, 0)
            glViewport(0, 0, w, h)
            glEnable(GL_DEPTH_TEST)
            glDepthMask(true)
            glDisable(GL_BLEND)
            glClear(GL_COLOR_BUFFER_BIT or GL_DEPTH_BUFFER_BIT)

            renderSceneModels(pGpu, sGpu, drawPrimary, drawSecondary, mode)
        }

        // Crisp overlays on top of EDL or direct geometry
        renderOverlays(depthBufferHasScene = !useEdl)
    }

    private fun renderSceneModels(
        pGpu: GpuModel?,
        sGpu: GpuModel?,
        drawPrimary: Boolean,
        drawSecondary: Boolean,
        mode: CompareDisplayMode
    ) {
        if (geometryProgram == 0) return
        glUseProgram(geometryProgram)
        glUniformMatrix4fv(uGeomMvp, 1, false, mvpMat, 0)
        glUniformMatrix4fv(uGeomModelView, 1, false, modelViewMat, 0)
        glUniform1f(uGeomPointSize, pointSizePx.coerceIn(1f, 24f))
        glUniform1i(uGeomColorMode, colorMode.ordinal)

        val bounds = activeBoundsArr
        val norm = activeNormObj
        val clip = clipState
        if (clip.enabled && bounds != null && norm != null) {
            glUniform1i(uGeomClipEnabled, 1)
            glUniform1i(uGeomClipAxis, clip.axis.coerceIn(0, 2))
            glUniform1f(uGeomClipPlane, clip.planeNormalized(bounds, norm))
            glUniform1i(uGeomClipInvert, if (clip.inverted) 1 else 0)
        } else {
            glUniform1i(uGeomClipEnabled, 0)
        }

        val distinct = compareDistinctColors && sGpu != null

        if (drawPrimary && pGpu != null) {
            glDisable(GL_BLEND)
            glDepthMask(true)
            val tintPrimary = distinct && mode == CompareDisplayMode.OVERLAY
            drawModel(
                gpu = pGpu,
                overrideTint = tintPrimary,
                tintR = 0.20f,
                tintG = 0.86f,
                tintB = 0.84f,
                tintAmount = 0.62f,
                alpha = 1f
            )
        }

        if (drawSecondary && sGpu != null) {
            val isOverlayBlend = drawPrimary && mode == CompareDisplayMode.OVERLAY
            val alpha = if (isOverlayBlend) compareAlpha.coerceIn(0.05f, 1f) else 1f
            if (isOverlayBlend && alpha < 0.999f) {
                glEnable(GL_BLEND)
                glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA)
                glDepthMask(false)
            } else {
                glDisable(GL_BLEND)
                glDepthMask(true)
            }
            drawModel(
                gpu = sGpu,
                overrideTint = distinct,
                tintR = 0.98f,
                tintG = 0.66f,
                tintB = 0.22f,
                tintAmount = 0.78f,
                alpha = alpha
            )
            glDepthMask(true)
            glDisable(GL_BLEND)
        }

        disableGeometryAttribs()
        glBindBuffer(GL_ARRAY_BUFFER, 0)
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0)
    }

    private fun drawModel(
        gpu: GpuModel,
        overrideTint: Boolean,
        tintR: Float,
        tintG: Float,
        tintB: Float,
        tintAmount: Float,
        alpha: Float
    ) {
        if (gpu.vbo == 0 || gpu.vertexCount <= 0) return

        glUniform1f(uGeomMinY, gpu.minY)
        glUniform1f(uGeomMaxY, gpu.maxY)
        glUniform1f(uGeomMinZ, gpu.minZ)
        glUniform1f(uGeomMaxZ, gpu.maxZ)
        glUniform1i(uGeomOverrideTint, if (overrideTint) 1 else 0)
        glUniform3f(uGeomTintColor, tintR, tintG, tintB)
        glUniform1f(uGeomTintAmount, tintAmount)
        glUniform1f(uGeomAlpha, alpha)

        bindGeometryVbo(gpu.vbo)

        if (!gpu.mesh) {
            glUniform1i(uGeomRenderMode, 0)
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0)
            glDrawArrays(GL_POINTS, 0, gpu.vertexCount)
            return
        }

        when (meshStyle) {
            MeshStyle.SOLID -> {
                glUniform1i(uGeomRenderMode, 1)
                drawTriangles(gpu)
            }
            MeshStyle.WIREFRAME -> {
                glUniform1i(uGeomRenderMode, 2)
                glLineWidth(1.4f)
                drawWireframe(gpu)
            }
            MeshStyle.SOLID_WIREFRAME -> {
                glUniform1i(uGeomRenderMode, 1)
                glEnable(GL_POLYGON_OFFSET_FILL)
                glPolygonOffset(1.0f, 1.0f)
                drawTriangles(gpu)
                glDisable(GL_POLYGON_OFFSET_FILL)

                glUniform1i(uGeomRenderMode, 2)
                glUniform1i(uGeomOverrideTint, 1)
                glUniform3f(uGeomTintColor, 0.03f, 0.13f, 0.16f)
                glUniform1f(uGeomTintAmount, 0.85f)
                glUniform1f(uGeomAlpha, 0.65f * alpha)
                glEnable(GL_BLEND)
                glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA)
                glDepthMask(false)
                glLineWidth(1.2f)
                drawWireframe(gpu)
                glDepthMask(true)
                if (alpha >= 0.999f) glDisable(GL_BLEND)
            }
            MeshStyle.ZEBRA -> {
                glUniform1i(uGeomRenderMode, 3)
                drawTriangles(gpu)
            }
        }
    }

    private fun drawTriangles(gpu: GpuModel) {
        if (gpu.ibo != 0 && gpu.indexCount > 0) {
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, gpu.ibo)
            glDrawElements(GL_TRIANGLES, gpu.indexCount, GL_UNSIGNED_INT, 0)
        } else {
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0)
            glDrawArrays(GL_TRIANGLES, 0, gpu.vertexCount)
        }
    }

    private fun drawWireframe(gpu: GpuModel) {
        if (gpu.edgeIbo == 0) {
            buildEdgeIbo(gpu)
        }
        if (gpu.edgeIbo != 0 && gpu.edgeIndexCount > 0) {
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, gpu.edgeIbo)
            glDrawElements(GL_LINES, gpu.edgeIndexCount, GL_UNSIGNED_INT, 0)
        }
    }

    private fun buildEdgeIbo(gpu: GpuModel) {
        val raw = gpu.rawIndices
        val triCount = if (raw != null) raw.size / 3 else gpu.vertexCount / 3
        if (triCount <= 0) return
        val edgeCount = triCount * 6
        val edges = IntArray(edgeCount)
        var at = 0
        if (raw != null) {
            for (i in 0 until triCount * 3 step 3) {
                val a = raw[i]
                val b = raw[i + 1]
                val c = raw[i + 2]
                edges[at++] = a; edges[at++] = b
                edges[at++] = b; edges[at++] = c
                edges[at++] = c; edges[at++] = a
            }
        } else {
            for (i in 0 until triCount * 3 step 3) {
                edges[at++] = i; edges[at++] = i + 1
                edges[at++] = i + 1; edges[at++] = i + 2
                edges[at++] = i + 2; edges[at++] = i
            }
        }
        gpu.edgeIbo = uploadIntBuffer(edges, GL_ELEMENT_ARRAY_BUFFER, GL_STATIC_DRAW)
        gpu.edgeIndexCount = edgeCount
    }

    private fun renderOverlays(depthBufferHasScene: Boolean) {
        if (overlayProgram == 0) return
        glUseProgram(overlayProgram)
        glUniformMatrix4fv(uOvMvp, 1, false, mvpMat, 0)
        glUniform1i(uOvRoundPoint, 0)
        glUniform1f(uOvPointSize, 1f)

        val bounds = activeBoundsArr
        val norm = activeNormObj

        // 1. Defect overlay (boundary holes in amber #F59E0B, non-manifold edges in red #EF4444)
        if (showDefects && (boundaryVertexCount > 0 || nonManifoldVertexCount > 0)) {
            if (depthBufferHasScene) {
                glEnable(GL_DEPTH_TEST)
                glDepthRangef(0f, 0.998f)
            } else {
                glDisable(GL_DEPTH_TEST)
            }
            glEnable(GL_BLEND)
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA)
            glDepthMask(false)
            glLineWidth(3.0f)

            if (boundaryVbo != 0 && boundaryVertexCount > 0) {
                glUniform4f(uOvColor, 0.961f, 0.620f, 0.043f, 0.95f)
                drawOverlayBuffer(boundaryVbo, GL_LINES, boundaryVertexCount)
            }
            if (nonManifoldVbo != 0 && nonManifoldVertexCount > 0) {
                glUniform4f(uOvColor, 0.937f, 0.267f, 0.267f, 0.98f)
                drawOverlayBuffer(nonManifoldVbo, GL_LINES, nonManifoldVertexCount)
            }

            glDepthMask(true)
            glDisable(GL_BLEND)
            glDepthRangef(0f, 1f)
        }

        // 2. Cross-section cut-plane wireframe rectangle
        if (clipState.enabled && bounds != null && norm != null) {
            drawClipFrame(bounds, norm)
        }

        // 3. 3D measurement segments & anchor points (always visible on top)
        val snap = measurementSnapshot
        if (snap != null && norm != null && snap.hasAny) {
            drawMeasurementsOverlay(snap, norm)
        }

        // 4. Coordinate axes
        if (axes && axisVbo != 0) {
            glDisable(GL_DEPTH_TEST)
            glLineWidth(2.2f)
            bindOverlayPos(axisVbo)
            // X = coral red, Y = emerald green, Z = sky blue
            glUniform4f(uOvColor, 0.98f, 0.36f, 0.34f, 0.95f)
            glDrawArrays(GL_LINES, 0, 2)
            glUniform4f(uOvColor, 0.30f, 0.90f, 0.56f, 0.95f)
            glDrawArrays(GL_LINES, 2, 2)
            glUniform4f(uOvColor, 0.32f, 0.68f, 0.98f, 0.95f)
            glDrawArrays(GL_LINES, 4, 2)
            glEnable(GL_DEPTH_TEST)
        }

        glDisableVertexAttribArray(0)
        glBindBuffer(GL_ARRAY_BUFFER, 0)
    }

    private fun drawClipFrame(bounds: FloatArray, norm: TransformNorm) {
        val axis = clipState.axis.coerceIn(0, 2)
        val plane = clipState.planeNormalized(bounds, norm)
        val minN = norm.toNormalized(bounds[0], bounds[1], bounds[2])
        val maxN = norm.toNormalized(bounds[3], bounds[4], bounds[5])
        val pad = 0.08f
        val x0 = minN[0] - pad; val x1 = maxN[0] + pad
        val y0 = minN[1] - pad; val y1 = maxN[1] + pad
        val z0 = minN[2] - pad; val z1 = maxN[2] + pad

        when (axis) {
            0 -> {
                clipFrameVerts[0] = plane; clipFrameVerts[1] = y0; clipFrameVerts[2] = z0
                clipFrameVerts[3] = plane; clipFrameVerts[4] = y1; clipFrameVerts[5] = z0
                clipFrameVerts[6] = plane; clipFrameVerts[7] = y1; clipFrameVerts[8] = z1
                clipFrameVerts[9] = plane; clipFrameVerts[10] = y0; clipFrameVerts[11] = z1
            }
            1 -> {
                clipFrameVerts[0] = x0; clipFrameVerts[1] = plane; clipFrameVerts[2] = z0
                clipFrameVerts[3] = x1; clipFrameVerts[4] = plane; clipFrameVerts[5] = z0
                clipFrameVerts[6] = x1; clipFrameVerts[7] = plane; clipFrameVerts[8] = z1
                clipFrameVerts[9] = x0; clipFrameVerts[10] = plane; clipFrameVerts[11] = z1
            }
            else -> {
                clipFrameVerts[0] = x0; clipFrameVerts[1] = y0; clipFrameVerts[2] = plane
                clipFrameVerts[3] = x1; clipFrameVerts[4] = y0; clipFrameVerts[5] = plane
                clipFrameVerts[6] = x1; clipFrameVerts[7] = y1; clipFrameVerts[8] = plane
                clipFrameVerts[9] = x0; clipFrameVerts[10] = y1; clipFrameVerts[11] = plane
            }
        }

        if (clipFrameVbo == 0) {
            clipFrameVbo = genOneBuffer()
        }
        uploadFloatIntoExisting(clipFrameVbo, clipFrameVerts, GL_DYNAMIC_DRAW)

        glDisable(GL_DEPTH_TEST)
        glEnable(GL_BLEND)
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA)
        glLineWidth(2.2f)
        glUniform4f(uOvColor, 0.25f, 0.90f, 0.84f, 0.72f)
        drawOverlayBuffer(clipFrameVbo, GL_LINE_LOOP, 4)
        glDisable(GL_BLEND)
        glEnable(GL_DEPTH_TEST)
    }

    private fun drawMeasurementsOverlay(snap: MeasurementSnapshot, norm: TransformNorm) {
        if (dynamicOverlayVbo == 0) {
            dynamicOverlayVbo = genOneBuffer()
        }

        glDisable(GL_DEPTH_TEST)
        glEnable(GL_BLEND)
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA)

        // Completed measurement lines
        if (snap.completedLinesMm.isNotEmpty()) {
            val linesN = normalizePositions(snap.completedLinesMm, norm)
            uploadFloatIntoExisting(dynamicOverlayVbo, linesN, GL_DYNAMIC_DRAW)
            glUniform1i(uOvRoundPoint, 0)
            glLineWidth(3.6f)
            glUniform4f(uOvColor, 0.22f, 0.95f, 0.77f, 0.96f)
            drawOverlayBuffer(dynamicOverlayVbo, GL_LINES, linesN.size / 3)
        }

        // Completed anchor points
        if (snap.completedPointsMm.isNotEmpty()) {
            val ptsN = normalizePositions(snap.completedPointsMm, norm)
            uploadFloatIntoExisting(dynamicOverlayVbo, ptsN, GL_DYNAMIC_DRAW)
            glUniform1i(uOvRoundPoint, 1)
            glUniform1f(uOvPointSize, 15f)
            glUniform4f(uOvColor, 0.22f, 0.95f, 0.77f, 1.0f)
            drawOverlayBuffer(dynamicOverlayVbo, GL_POINTS, ptsN.size / 3)
            glUniform1f(uOvPointSize, 7f)
            glUniform4f(uOvColor, 1.0f, 1.0f, 1.0f, 1.0f)
            drawOverlayBuffer(dynamicOverlayVbo, GL_POINTS, ptsN.size / 3)
        }

        // Active preview line
        snap.previewLineMm?.let { preview ->
            val previewN = normalizePositions(preview, norm)
            uploadFloatIntoExisting(dynamicOverlayVbo, previewN, GL_DYNAMIC_DRAW)
            glUniform1i(uOvRoundPoint, 0)
            glLineWidth(3.0f)
            glUniform4f(uOvColor, 0.98f, 0.75f, 0.14f, 0.95f)
            drawOverlayBuffer(dynamicOverlayVbo, GL_LINES, previewN.size / 3)
        }

        // Pending start point
        snap.pendingStartMm?.let { p1 ->
            val p1N = norm.toNormalized(p1[0], p1[1], p1[2])
            uploadFloatIntoExisting(dynamicOverlayVbo, p1N, GL_DYNAMIC_DRAW)
            glUniform1i(uOvRoundPoint, 1)
            glUniform1f(uOvPointSize, 18f)
            glUniform4f(uOvColor, 0.18f, 0.92f, 0.72f, 1.0f)
            drawOverlayBuffer(dynamicOverlayVbo, GL_POINTS, 1)
            glUniform1f(uOvPointSize, 9f)
            glUniform4f(uOvColor, 1.0f, 1.0f, 1.0f, 1.0f)
            drawOverlayBuffer(dynamicOverlayVbo, GL_POINTS, 1)
        }

        // Active hover preview point
        snap.activePreviewMm?.let { p2 ->
            val p2N = norm.toNormalized(p2[0], p2[1], p2[2])
            uploadFloatIntoExisting(dynamicOverlayVbo, p2N, GL_DYNAMIC_DRAW)
            glUniform1i(uOvRoundPoint, 1)
            glUniform1f(uOvPointSize, 17f)
            glUniform4f(uOvColor, 0.98f, 0.75f, 0.14f, 0.98f)
            drawOverlayBuffer(dynamicOverlayVbo, GL_POINTS, 1)
            glUniform1f(uOvPointSize, 8f)
            glUniform4f(uOvColor, 1.0f, 1.0f, 1.0f, 1.0f)
            drawOverlayBuffer(dynamicOverlayVbo, GL_POINTS, 1)
        }

        glUniform1i(uOvRoundPoint, 0)
        glDisable(GL_BLEND)
        glEnable(GL_DEPTH_TEST)
    }

    // ---- Touch Handling ----

    override fun onTouchEvent(event: MotionEvent): Boolean {
        scaler.onTouchEvent(event)
        val count = event.pointerCount
        var sx = 0f
        var sy = 0f
        for (i in 0 until count) {
            sx += event.getX(i)
            sy += event.getY(i)
        }
        val x = sx / count
        val y = sy / count

        val action = event.actionMasked
        if (measureMode) {
            when (action) {
                MotionEvent.ACTION_DOWN -> {
                    inMeasureDrag = true
                    val hit = pickAt(x, y)
                    lastMeasureHit = hit
                    onMeasureDrag?.invoke(x, y, hit)
                }
                MotionEvent.ACTION_POINTER_DOWN -> {
                    if (inMeasureDrag) {
                        inMeasureDrag = false
                        lastMeasureHit = null
                    }
                }
                MotionEvent.ACTION_MOVE -> {
                    if (count == 1 && inMeasureDrag) {
                        val hit = pickAt(x, y)
                        lastMeasureHit = hit
                        onMeasureDrag?.invoke(x, y, hit)
                    } else if (count >= 2 && pointers == count) {
                        panX += (x - lastX) / max(viewportW, 1) * 2.5f
                        panY -= (y - lastY) / max(viewportH, 1) * 2.5f
                        requestRender()
                    }
                }
                MotionEvent.ACTION_UP -> {
                    if (inMeasureDrag) {
                        val commitHit = lastMeasureHit ?: pickAt(x, y)
                        inMeasureDrag = false
                        lastMeasureHit = null
                        onMeasureCommit?.invoke(commitHit)
                    }
                    performClick()
                }
                MotionEvent.ACTION_CANCEL -> {
                    inMeasureDrag = false
                    lastMeasureHit = null
                }
            }
            pointers = if (action == MotionEvent.ACTION_POINTER_UP || action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) 0 else count
            lastX = x
            lastY = y
            return true
        }

        if (action == MotionEvent.ACTION_MOVE && pointers == count) {
            if (count == 1) {
                yaw += (x - lastX) * 0.35f
                pitch = (pitch + (y - lastY) * 0.35f).coerceIn(-89f, 89f)
            } else {
                panX += (x - lastX) / max(viewportW, 1) * 2.5f
                panY -= (y - lastY) / max(viewportH, 1) * 2.5f
            }
            requestRender()
        }
        pointers = if (action == MotionEvent.ACTION_POINTER_UP || action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) 0 else count
        lastX = x
        lastY = y
        if (action == MotionEvent.ACTION_UP) performClick()
        return true
    }

    override fun performClick(): Boolean {
        super.performClick()
        return true
    }

    private fun pickAt(touchX: Float, touchY: Float): PickHit? {
        val norm = activeNormObj ?: return null
        val mvp = cachedMvp ?: return null
        val geom = if (compareMode == CompareDisplayMode.SECONDARY_ONLY && secondarySource != null) {
            secondarySource
        } else {
            primarySource
        } ?: return null
        val w = viewportW
        val h = viewportH
        if (w <= 0 || h <= 0) return null
        return ModelPicker.pickNearest(
            geometry = geom,
            norm = norm,
            mvp = mvp,
            viewportW = w,
            viewportH = h,
            touchX = touchX,
            touchY = touchY,
            clip = clipState,
            maxRadiusPx = 96f
        )
    }

    // ---- Internal GL Resource Management ----

    private fun recomputeNormalizationAndUploadAll() {
        val primary = primarySource
        val secondary = secondarySource
        val combinedBounds = when {
            primary != null && secondary != null -> TransformNorm.combineBounds(primary.bounds, secondary.bounds)
            primary != null -> primary.bounds.copyOf()
            secondary != null -> secondary.bounds.copyOf()
            else -> null
        }
        activeBoundsArr = combinedBounds
        val norm = combinedBounds?.let { TransformNorm.fromBounds(it) }
        activeNormObj = norm

        primaryGpu?.release(deleteGl = geometryProgram != 0)
        primaryGpu = if (primary != null && norm != null && geometryProgram != 0) {
            uploadGeometry(primary, norm)
        } else {
            null
        }

        secondaryGpu?.release(deleteGl = geometryProgram != 0)
        secondaryGpu = if (secondary != null && norm != null && geometryProgram != 0) {
            uploadGeometry(secondary, norm)
        } else {
            null
        }

        uploadDefectBuffers()
    }

    private fun uploadGeometry(geometry: Geometry, norm: TransformNorm): GpuModel {
        val count = geometry.count
        val src = geometry.vertices
        val normalized = FloatArray(src.size)
        var minY = Float.POSITIVE_INFINITY
        var maxY = Float.NEGATIVE_INFINITY
        var minZ = Float.POSITIVE_INFINITY
        var maxZ = Float.NEGATIVE_INFINITY

        val cx = norm.centerX
        val cy = norm.centerY
        val cz = norm.centerZ
        val s = norm.scale

        for (i in 0 until count) {
            val base = i * 9
            val nx = (src[base] - cx) * s
            val ny = (src[base + 1] - cy) * s
            val nz = (src[base + 2] - cz) * s
            normalized[base] = nx
            normalized[base + 1] = ny
            normalized[base + 2] = nz
            normalized[base + 3] = src[base + 3]
            normalized[base + 4] = src[base + 4]
            normalized[base + 5] = src[base + 5]
            normalized[base + 6] = src[base + 6]
            normalized[base + 7] = src[base + 7]
            normalized[base + 8] = src[base + 8]
            minY = min(minY, ny)
            maxY = max(maxY, ny)
            minZ = min(minZ, nz)
            maxZ = max(maxZ, nz)
        }

        if (!minY.isFinite() || !maxY.isFinite()) {
            minY = -0.9f; maxY = 0.9f
        }
        if (!minZ.isFinite() || !maxZ.isFinite()) {
            minZ = -0.9f; maxZ = 0.9f
        }

        val vbo = uploadFloatBuffer(normalized, GL_ARRAY_BUFFER, GL_STATIC_DRAW)
        val rawIdx = geometry.indices
        val ibo = if (geometry.mesh && rawIdx != null && rawIdx.isNotEmpty()) {
            uploadIntBuffer(rawIdx, GL_ELEMENT_ARRAY_BUFFER, GL_STATIC_DRAW)
        } else {
            0
        }

        return GpuModel(
            vbo = vbo,
            ibo = ibo,
            edgeIbo = 0,
            vertexCount = count,
            indexCount = rawIdx?.size ?: 0,
            edgeIndexCount = 0,
            mesh = geometry.mesh,
            minY = minY,
            maxY = maxY,
            minZ = minZ,
            maxZ = maxZ,
            rawIndices = if (geometry.mesh) rawIdx else null
        )
    }

    private fun uploadDefectBuffers() {
        releaseDefectBuffers(deleteGl = overlayProgram != 0)
        val report = defectReport ?: return
        val norm = activeNormObj ?: return
        if (overlayProgram == 0) return

        if (report.boundaryLineSegments.isNotEmpty()) {
            val normalized = normalizePositions(report.boundaryLineSegments, norm)
            boundaryVbo = uploadFloatBuffer(normalized, GL_ARRAY_BUFFER, GL_STATIC_DRAW)
            boundaryVertexCount = normalized.size / 3
        }
        if (report.nonManifoldLineSegments.isNotEmpty()) {
            val normalized = normalizePositions(report.nonManifoldLineSegments, norm)
            nonManifoldVbo = uploadFloatBuffer(normalized, GL_ARRAY_BUFFER, GL_STATIC_DRAW)
            nonManifoldVertexCount = normalized.size / 3
        }
    }

    private fun releaseDefectBuffers(deleteGl: Boolean) {
        if (deleteGl) {
            if (boundaryVbo != 0) glDeleteBuffers(1, intArrayOf(boundaryVbo), 0)
            if (nonManifoldVbo != 0) glDeleteBuffers(1, intArrayOf(nonManifoldVbo), 0)
        }
        boundaryVbo = 0
        boundaryVertexCount = 0
        nonManifoldVbo = 0
        nonManifoldVertexCount = 0
    }

    private fun uploadAxisBuffer() {
        val origin = -1.04f
        val len = 0.4f
        val axis = floatArrayOf(
            // X
            origin, origin, origin,
            origin + len, origin, origin,
            // Y
            origin, origin, origin,
            origin, origin + len, origin,
            // Z
            origin, origin, origin,
            origin, origin, origin + len
        )
        axisVbo = uploadFloatBuffer(axis, GL_ARRAY_BUFFER, GL_STATIC_DRAW)
    }

    private fun normalizePositions(srcMm: FloatArray, norm: TransformNorm): FloatArray {
        val out = FloatArray(srcMm.size)
        val cx = norm.centerX
        val cy = norm.centerY
        val cz = norm.centerZ
        val s = norm.scale
        var i = 0
        while (i + 2 < srcMm.size) {
            out[i] = (srcMm[i] - cx) * s
            out[i + 1] = (srcMm[i + 1] - cy) * s
            out[i + 2] = (srcMm[i + 2] - cz) * s
            i += 3
        }
        return out
    }

    private fun compileAllPrograms() {
        geometryProgram = ViewerShaders.compileProgram(
            ViewerShaders.GEOMETRY_VERTEX,
            ViewerShaders.GEOMETRY_FRAGMENT
        )
        uGeomMvp = glGetUniformLocation(geometryProgram, "uMvp")
        uGeomModelView = glGetUniformLocation(geometryProgram, "uModelView")
        uGeomPointSize = glGetUniformLocation(geometryProgram, "uPointSize")
        uGeomRenderMode = glGetUniformLocation(geometryProgram, "uRenderMode")
        uGeomColorMode = glGetUniformLocation(geometryProgram, "uColorMode")
        uGeomMinY = glGetUniformLocation(geometryProgram, "uMinY")
        uGeomMaxY = glGetUniformLocation(geometryProgram, "uMaxY")
        uGeomMinZ = glGetUniformLocation(geometryProgram, "uMinZ")
        uGeomMaxZ = glGetUniformLocation(geometryProgram, "uMaxZ")
        uGeomClipEnabled = glGetUniformLocation(geometryProgram, "uClipEnabled")
        uGeomClipAxis = glGetUniformLocation(geometryProgram, "uClipAxis")
        uGeomClipPlane = glGetUniformLocation(geometryProgram, "uClipPlane")
        uGeomClipInvert = glGetUniformLocation(geometryProgram, "uClipInvert")
        uGeomOverrideTint = glGetUniformLocation(geometryProgram, "uOverrideTint")
        uGeomTintColor = glGetUniformLocation(geometryProgram, "uTintColor")
        uGeomTintAmount = glGetUniformLocation(geometryProgram, "uTintAmount")
        uGeomAlpha = glGetUniformLocation(geometryProgram, "uAlpha")

        edlProgram = ViewerShaders.compileProgram(
            ViewerShaders.EDL_VERTEX,
            ViewerShaders.EDL_FRAGMENT
        )
        uEdlColorTex = glGetUniformLocation(edlProgram, "uColorTex")
        uEdlDepthTex = glGetUniformLocation(edlProgram, "uDepthTex")
        uEdlTexelSize = glGetUniformLocation(edlProgram, "uTexelSize")
        uEdlNear = glGetUniformLocation(edlProgram, "uNear")
        uEdlFar = glGetUniformLocation(edlProgram, "uFar")
        uEdlStrength = glGetUniformLocation(edlProgram, "uEdlStrength")
        uEdlRadius = glGetUniformLocation(edlProgram, "uEdlRadius")

        overlayProgram = ViewerShaders.compileProgram(
            ViewerShaders.OVERLAY_VERTEX,
            ViewerShaders.OVERLAY_FRAGMENT
        )
        uOvMvp = glGetUniformLocation(overlayProgram, "uMvp")
        uOvPointSize = glGetUniformLocation(overlayProgram, "uPointSize")
        uOvColor = glGetUniformLocation(overlayProgram, "uColor")
        uOvRoundPoint = glGetUniformLocation(overlayProgram, "uRoundPoint")
    }

    private fun ensureEdlFramebuffer(w: Int, h: Int) {
        if (fboReady && fboWidth == w && fboHeight == h) return
        releaseEdlFramebuffer()

        // Try DEPTH_COMPONENT24 first, then fall back to DEPTH_COMPONENT16 on limited drivers
        if (!tryCreateEdlFbo(w, h, GL_DEPTH_COMPONENT24, GL_UNSIGNED_INT)) {
            releaseEdlFramebuffer()
            if (!tryCreateEdlFbo(w, h, GL_DEPTH_COMPONENT16, GL_UNSIGNED_SHORT)) {
                releaseEdlFramebuffer()
                fboReady = false
                return
            }
        }
        fboWidth = w
        fboHeight = h
        fboReady = true
    }

    private fun tryCreateEdlFbo(w: Int, h: Int, depthInternalFormat: Int, depthType: Int): Boolean {
        val fbos = IntArray(1)
        glGenFramebuffers(1, fbos, 0)
        fboId = fbos[0]
        if (fboId == 0) return false

        val textures = IntArray(2)
        glGenTextures(2, textures, 0)
        fboColorTex = textures[0]
        fboDepthTex = textures[1]
        if (fboColorTex == 0 || fboDepthTex == 0) return false

        // Color attachment (RGBA8)
        glBindTexture(GL_TEXTURE_2D, fboColorTex)
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST)
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST)
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE)
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE)
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, null)

        // Depth attachment (sampleable depth texture)
        glBindTexture(GL_TEXTURE_2D, fboDepthTex)
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST)
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST)
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE)
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE)
        glTexImage2D(GL_TEXTURE_2D, 0, depthInternalFormat, w, h, 0, GL_DEPTH_COMPONENT, depthType, null)
        glBindTexture(GL_TEXTURE_2D, 0)

        glBindFramebuffer(GL_FRAMEBUFFER, fboId)
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, fboColorTex, 0)
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, fboDepthTex, 0)
        val status = glCheckFramebufferStatus(GL_FRAMEBUFFER)
        glBindFramebuffer(GL_FRAMEBUFFER, 0)
        return status == GL_FRAMEBUFFER_COMPLETE
    }

    private fun releaseEdlFramebuffer() {
        if (fboColorTex != 0) {
            glDeleteTextures(1, intArrayOf(fboColorTex), 0)
            fboColorTex = 0
        }
        if (fboDepthTex != 0) {
            glDeleteTextures(1, intArrayOf(fboDepthTex), 0)
            fboDepthTex = 0
        }
        if (fboId != 0) {
            glDeleteFramebuffers(1, intArrayOf(fboId), 0)
            fboId = 0
        }
        fboWidth = 0
        fboHeight = 0
        fboReady = false
    }

    private fun bindGeometryVbo(vbo: Int) {
        glBindBuffer(GL_ARRAY_BUFFER, vbo)
        glEnableVertexAttribArray(0)
        glVertexAttribPointer(0, 3, GL_FLOAT, false, STRIDE_BYTES, 0)
        glEnableVertexAttribArray(1)
        glVertexAttribPointer(1, 3, GL_FLOAT, false, STRIDE_BYTES, 12)
        glEnableVertexAttribArray(2)
        glVertexAttribPointer(2, 3, GL_FLOAT, false, STRIDE_BYTES, 24)
    }

    private fun disableGeometryAttribs() {
        glDisableVertexAttribArray(0)
        glDisableVertexAttribArray(1)
        glDisableVertexAttribArray(2)
    }

    private fun bindOverlayPos(vbo: Int) {
        glBindBuffer(GL_ARRAY_BUFFER, vbo)
        glEnableVertexAttribArray(0)
        glVertexAttribPointer(0, 3, GL_FLOAT, false, 12, 0)
    }

    private fun drawOverlayBuffer(vbo: Int, mode: Int, count: Int) {
        if (vbo == 0 || count <= 0) return
        bindOverlayPos(vbo)
        glDrawArrays(mode, 0, count)
    }

    private fun genOneBuffer(): Int {
        val ids = IntArray(1)
        glGenBuffers(1, ids, 0)
        return ids[0]
    }

    private fun uploadFloatBuffer(values: FloatArray, target: Int, usage: Int): Int {
        val id = genOneBuffer()
        val buf = toFloatBuffer(values)
        glBindBuffer(target, id)
        glBufferData(target, values.size * 4, buf, usage)
        glBindBuffer(target, 0)
        return id
    }

    private fun uploadFloatIntoExisting(id: Int, values: FloatArray, usage: Int) {
        val buf = toFloatBuffer(values)
        glBindBuffer(GL_ARRAY_BUFFER, id)
        glBufferData(GL_ARRAY_BUFFER, values.size * 4, buf, usage)
        glBindBuffer(GL_ARRAY_BUFFER, 0)
    }

    private fun uploadIntBuffer(values: IntArray, target: Int, usage: Int): Int {
        val id = genOneBuffer()
        val buf = toIntBuffer(values)
        glBindBuffer(target, id)
        glBufferData(target, values.size * 4, buf, usage)
        glBindBuffer(target, 0)
        return id
    }

    private fun toFloatBuffer(values: FloatArray): FloatBuffer =
        ByteBuffer.allocateDirect(values.size * 4)
            .order(ByteOrder.nativeOrder())
            .asFloatBuffer()
            .apply {
                put(values)
                position(0)
            }

    private fun toIntBuffer(values: IntArray): IntBuffer =
        ByteBuffer.allocateDirect(values.size * 4)
            .order(ByteOrder.nativeOrder())
            .asIntBuffer()
            .apply {
                put(values)
                position(0)
            }

    private fun maybeNotifyViewTransformChanged() {
        val cb = onViewTransformChanged ?: return
        val hasLabels = measurementSnapshot?.hasAny == true || measureMode
        if (!hasLabels) return
        var changed = !hasNotifiedMvp
        if (!changed) {
            for (i in 0..15) {
                if (abs(mvpMat[i] - lastNotifiedMvp[i]) > 1e-4f) {
                    changed = true
                    break
                }
            }
        }
        if (changed) {
            System.arraycopy(mvpMat, 0, lastNotifiedMvp, 0, 16)
            hasNotifiedMvp = true
            if (transformNotifyPending.compareAndSet(false, true)) {
                post {
                    transformNotifyPending.set(false)
                    cb.invoke()
                }
            }
        }
    }

    companion object {
        private const val STRIDE_BYTES = 36 // 9 floats * 4 bytes
        private const val NEAR_PLANE = 0.04f
        private const val FAR_PLANE = 100f
    }
}
