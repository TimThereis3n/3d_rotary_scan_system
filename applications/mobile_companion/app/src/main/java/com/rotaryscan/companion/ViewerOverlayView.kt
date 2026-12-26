package com.rotaryscan.companion

import android.content.Context
import android.graphics.*
import android.view.View
import java.util.Locale
import kotlin.math.hypot
import kotlin.math.sqrt

/**
 * Transparent precision HUD drawn directly over [ModelSurface].
 * Renders projected 3D measurement badges, pending pick lines, and a finger-offset
 * crosshair magnifier loupe during touch-drag picking in measure mode.
 */
class ViewerOverlayView(context: Context) : View(context) {
    var surface: ModelSurface? = null
    private var measurements: List<MeasurementRecord> = emptyList()
    private var pendingStartMm: FloatArray? = null
    private var activePreviewMm: FloatArray? = null
    var measureMode: Boolean = false
        set(value) {
            if (field != value) {
                field = value
                if (!value) loupeActive = false
                invalidate()
            }
        }

    private var loupeActive = false
    private var loupeTouchX = 0f
    private var loupeTouchY = 0f
    private var loupeHit: PickHit? = null

    private val density = context.resources.displayMetrics.density
    private fun dp(v: Float) = v * density

    private val lineHaloPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.argb(170, 8, 18, 25)
        strokeWidth = dp(4.2f)
        style = Paint.Style.STROKE
        strokeCap = Paint.Cap.ROUND
    }
    private val linePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.rgb(117, 232, 198)
        strokeWidth = dp(2.0f)
        style = Paint.Style.STROKE
        strokeCap = Paint.Cap.ROUND
    }
    private val dashedPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.rgb(252, 211, 77)
        strokeWidth = dp(2.0f)
        style = Paint.Style.STROKE
        strokeCap = Paint.Cap.ROUND
        pathEffect = DashPathEffect(floatArrayOf(dp(7f), dp(5f)), 0f)
    }
    private val dotFillPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.FILL }
    private val dotStrokePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeWidth = dp(1.8f)
        color = Color.rgb(12, 22, 29)
    }
    private val badgeBgPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.FILL
        color = Color.argb(228, 13, 27, 36)
    }
    private val badgeBorderPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeWidth = dp(1.1f)
        color = Color.rgb(94, 234, 212)
    }
    private val badgeTextPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.WHITE
        textSize = dp(11.5f)
        typeface = Typeface.DEFAULT_BOLD
        textAlign = Paint.Align.CENTER
    }
    private val smallLabelPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.rgb(226, 244, 237)
        textSize = dp(10.5f)
        typeface = Typeface.DEFAULT_BOLD
        textAlign = Paint.Align.CENTER
    }
    private val loupeFillPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.FILL
        color = Color.argb(215, 11, 22, 30)
    }
    private val loupeGridPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeWidth = dp(0.8f)
        color = Color.argb(65, 160, 215, 200)
    }
    private val loupeRingPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeWidth = dp(2.4f)
    }
    private val loupeOuterShadowPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeWidth = dp(5.5f)
        color = Color.argb(120, 0, 0, 0)
    }
    private val loupeCrossPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeWidth = dp(1.4f)
        strokeCap = Paint.Cap.ROUND
    }
    private val stemPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeWidth = dp(1.3f)
        color = Color.argb(150, 148, 224, 201)
        pathEffect = DashPathEffect(floatArrayOf(dp(4f), dp(4f)), 0f)
    }
    private val readoutTitlePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.rgb(137, 233, 197)
        textSize = dp(11f)
        typeface = Typeface.DEFAULT_BOLD
        textAlign = Paint.Align.CENTER
    }
    private val readoutSubPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.rgb(224, 236, 240)
        textSize = dp(10.5f)
        typeface = Typeface.MONOSPACE
        textAlign = Paint.Align.CENTER
    }

    private val rect = RectF()
    private val clipPath = Path()

    init {
        isClickable = false
        isFocusable = false
        importantForAccessibility = IMPORTANT_FOR_ACCESSIBILITY_NO
    }

    fun updateMeasurements(
        records: List<MeasurementRecord>,
        pendingStart: FloatArray?,
        preview: FloatArray?
    ) {
        measurements = records.toList()
        pendingStartMm = pendingStart?.copyOf()
        activePreviewMm = preview?.copyOf()
        invalidate()
    }

    fun updateLoupe(active: Boolean, touchX: Float = 0f, touchY: Float = 0f, hit: PickHit? = null) {
        loupeActive = active
        loupeTouchX = touchX
        loupeTouchY = touchY
        loupeHit = hit
        invalidate()
    }

    fun clearLoupe() {
        if (loupeActive) {
            loupeActive = false
            loupeHit = null
            invalidate()
        }
    }

    /** Burns active 3D measurement labels cleanly onto a screenshot bitmap canvas (no loupe). */
    fun drawOnto(canvas: Canvas) {
        drawMeasurements(canvas)
    }

    override fun onDraw(canvas: Canvas) {
        super.onDraw(canvas)
        drawMeasurements(canvas)
        if (measureMode && loupeActive) {
            drawLoupe(canvas)
        }
    }

    private fun drawMeasurements(canvas: Canvas) {
        val targetSurface = surface ?: return
        val accentMint = Color.rgb(94, 234, 212)
        val accentAmber = Color.rgb(252, 211, 77)

        for (record in measurements) {
            val s1 = targetSurface.projectMmToScreen(record.p1Mm)
            val s2 = targetSurface.projectMmToScreen(record.p2Mm)
            if (s1 != null && s2 != null) {
                canvas.drawLine(s1[0], s1[1], s2[0], s2[1], lineHaloPaint)
                canvas.drawLine(s1[0], s1[1], s2[0], s2[1], linePaint)
                drawEndpoint(canvas, s1[0], s1[1], accentMint)
                drawEndpoint(canvas, s2[0], s2[1], accentMint)
                val mx = (s1[0] + s2[0]) * 0.5f
                val my = (s1[1] + s2[1]) * 0.5f - dp(12f)
                drawPill(canvas, mx, my, String.format(Locale.US, "%.2f mm", record.distanceMm), accentMint)
            } else {
                if (s1 != null) drawEndpoint(canvas, s1[0], s1[1], accentMint)
                if (s2 != null) drawEndpoint(canvas, s2[0], s2[1], accentMint)
            }
        }

        val start = pendingStartMm
        if (start != null) {
            val s1 = targetSurface.projectMmToScreen(start)
            val preview = activePreviewMm
            val s2 = if (preview != null) targetSurface.projectMmToScreen(preview) else null
            if (s1 != null && s2 != null && preview != null) {
                canvas.drawLine(s1[0], s1[1], s2[0], s2[1], lineHaloPaint)
                canvas.drawLine(s1[0], s1[1], s2[0], s2[1], dashedPaint)
                drawEndpoint(canvas, s1[0], s1[1], accentAmber)
                drawEndpoint(canvas, s2[0], s2[1], accentMint)
                val dist = distMm(start, preview)
                val mx = (s1[0] + s2[0]) * 0.5f
                val my = (s1[1] + s2[1]) * 0.5f - dp(14f)
                drawPill(canvas, mx, my, String.format(Locale.US, "%.2f mm", dist), accentAmber)
            } else if (s1 != null) {
                drawEndpoint(canvas, s1[0], s1[1], accentAmber)
                drawPill(canvas, s1[0], s1[1] - dp(18f), "P1", accentAmber)
            }
        }
    }

    private fun drawEndpoint(canvas: Canvas, x: Float, y: Float, color: Int) {
        val r = dp(4.5f)
        dotFillPaint.color = color
        canvas.drawCircle(x, y, r, dotFillPaint)
        canvas.drawCircle(x, y, r, dotStrokePaint)
    }

    private fun drawPill(canvas: Canvas, cx: Float, cy: Float, text: String, borderColor: Int) {
        val textW = badgeTextPaint.measureText(text)
        val padH = dp(8.5f)
        val padV = dp(4.5f)
        val halfW = textW * 0.5f + padH
        val halfH = dp(7.5f) + padV * 0.5f
        val safeX = cx.coerceIn(halfW + dp(6f), (width - halfW - dp(6f)).coerceAtLeast(halfW + dp(6f)))
        val safeY = cy.coerceIn(halfH + dp(6f), (height - halfH - dp(6f)).coerceAtLeast(halfH + dp(6f)))
        rect.set(safeX - halfW, safeY - halfH, safeX + halfW, safeY + halfH)
        badgeBorderPaint.color = borderColor
        canvas.drawRoundRect(rect, halfH, halfH, badgeBgPaint)
        canvas.drawRoundRect(rect, halfH, halfH, badgeBorderPaint)
        val fm = badgeTextPaint.fontMetrics
        val baseline = safeY - (fm.ascent + fm.descent) * 0.5f
        canvas.drawText(text, safeX, baseline, badgeTextPaint)
    }

    private fun drawLoupe(canvas: Canvas) {
        val hit = loupeHit
        val snapped = hit != null
        val accent = if (snapped) Color.rgb(52, 211, 153) else Color.rgb(148, 163, 184)
        val radius = dp(48f)
        val offset = dp(112f)
        val edgePad = dp(14f)

        val cx = loupeTouchX.coerceIn(radius + edgePad, (width - radius - edgePad).coerceAtLeast(radius + edgePad))
        val preferAboveY = loupeTouchY - offset
        val cy = if (preferAboveY - radius >= edgePad) {
            preferAboveY
        } else {
            (loupeTouchY + offset).coerceAtMost((height - radius - edgePad).coerceAtLeast(radius + edgePad))
        }

        // Dashed stem linking the offset loupe to the exact finger contact spot.
        canvas.drawLine(loupeTouchX, loupeTouchY, cx, cy, stemPaint)
        dotFillPaint.color = if (snapped) Color.argb(230, 52, 211, 153) else Color.argb(180, 148, 163, 184)
        canvas.drawCircle(loupeTouchX, loupeTouchY, dp(3.5f), dotFillPaint)
        canvas.drawCircle(loupeTouchX, loupeTouchY, dp(3.5f), dotStrokePaint)

        // Loupe circular lens body (2.5x visual reticle aesthetic).
        canvas.drawCircle(cx, cy, radius, loupeOuterShadowPaint)
        canvas.drawCircle(cx, cy, radius, loupeFillPaint)

        clipPath.reset()
        clipPath.addCircle(cx, cy, radius - dp(1f), Path.Direction.CW)
        canvas.save()
        canvas.clipPath(clipPath)

        // Subtle magnified reticle grid inside lens.
        val step = dp(16f)
        var gx = -step * 2f
        while (gx <= step * 2f) {
            canvas.drawLine(cx + gx, cy - radius, cx + gx, cy + radius, loupeGridPaint)
            canvas.drawLine(cx - radius, cy + gx, cx + radius, cy + gx, loupeGridPaint)
            gx += step
        }

        // Offset marker showing where the snapped 3D point lies relative to the finger touch.
        if (hit != null) {
            val dx = (hit.screenX - loupeTouchX) * 2.5f
            val dy = (hit.screenY - loupeTouchY) * 2.5f
            val d = hypot(dx.toDouble(), dy.toDouble()).toFloat()
            val maxR = radius - dp(10f)
            val sx = if (d > maxR && d > 1e-4f) cx + dx * maxR / d else cx + dx
            val sy = if (d > maxR && d > 1e-4f) cy + dy * maxR / d else cy + dy
            dotFillPaint.color = accent
            canvas.drawCircle(sx, sy, dp(4.2f), dotFillPaint)
            loupeRingPaint.strokeWidth = dp(1.4f)
            loupeRingPaint.color = Color.WHITE
            canvas.drawCircle(sx, sy, dp(7.5f), loupeRingPaint)
        }

        // Center precision crosshair.
        loupeCrossPaint.color = accent
        val gap = dp(7f)
        val arm = dp(24f)
        canvas.drawLine(cx - arm, cy, cx - gap, cy, loupeCrossPaint)
        canvas.drawLine(cx + gap, cy, cx + arm, cy, loupeCrossPaint)
        canvas.drawLine(cx, cy - arm, cx, cy - gap, loupeCrossPaint)
        canvas.drawLine(cx, cy + gap, cx, cy + arm, loupeCrossPaint)
        canvas.drawCircle(cx, cy, dp(3f), loupeCrossPaint)

        // Small 2.5x magnification chip near top of lens.
        canvas.drawText("2.5×", cx, cy - radius + dp(15f), smallLabelPaint)
        canvas.restore()

        // Outer lens border ring.
        loupeRingPaint.strokeWidth = dp(2.4f)
        loupeRingPaint.color = accent
        canvas.drawCircle(cx, cy, radius, loupeRingPaint)

        // Live millimeter readout pill directly below or above the loupe.
        val topLine: String
        val bottomLine: String
        if (hit != null) {
            val start = pendingStartMm
            topLine = if (start != null) {
                String.format(Locale.US, "Δ %.2f mm", distMm(start, hit.sourceMm))
            } else {
                String.format(Locale.US, "已吸附 · %.0f px", hit.screenDistPx)
            }
            bottomLine = String.format(Locale.US, "X %.2f  Y %.2f  Z %.2f", hit.sourceMm[0], hit.sourceMm[1], hit.sourceMm[2])
        } else {
            topLine = "未吸附到模型表面"
            bottomLine = "移动手指对准点云或网格"
        }

        val boxW = maxOf(readoutTitlePaint.measureText(topLine), readoutSubPaint.measureText(bottomLine)) + dp(20f)
        val boxH = dp(36f)
        val boxBelowY = cy + radius + dp(8f)
        val boxTop = if (boxBelowY + boxH <= height - dp(8f)) boxBelowY else cy - radius - dp(8f) - boxH
        val safeBoxX = cx.coerceIn(boxW * 0.5f + dp(8f), (width - boxW * 0.5f - dp(8f)).coerceAtLeast(boxW * 0.5f + dp(8f)))
        rect.set(safeBoxX - boxW * 0.5f, boxTop, safeBoxX + boxW * 0.5f, boxTop + boxH)
        canvas.drawRoundRect(rect, dp(10f), dp(10f), badgeBgPaint)
        badgeBorderPaint.color = accent
        canvas.drawRoundRect(rect, dp(10f), dp(10f), badgeBorderPaint)
        readoutTitlePaint.color = if (snapped) Color.rgb(137, 233, 197) else Color.rgb(203, 213, 225)
        canvas.drawText(topLine, safeBoxX, boxTop + dp(15f), readoutTitlePaint)
        canvas.drawText(bottomLine, safeBoxX, boxTop + dp(29f), readoutSubPaint)
    }

    private fun distMm(a: FloatArray, b: FloatArray): Double {
        val dx = (b[0] - a[0]).toDouble()
        val dy = (b[1] - a[1]).toDouble()
        val dz = (b[2] - a[2]).toDouble()
        return sqrt(dx * dx + dy * dy + dz * dz)
    }
}
