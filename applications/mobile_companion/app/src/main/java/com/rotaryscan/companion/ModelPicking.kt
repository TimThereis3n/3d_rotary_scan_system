package com.rotaryscan.companion

import kotlin.math.abs
import kotlin.math.hypot
import kotlin.math.max
import kotlin.math.min
import kotlin.math.sqrt

data class TransformNorm(
    val centerX: Float,
    val centerY: Float,
    val centerZ: Float,
    val scale: Float
) {
    fun toNormalized(x: Float, y: Float, z: Float): FloatArray = floatArrayOf(
        (x - centerX) * scale,
        (y - centerY) * scale,
        (z - centerZ) * scale
    )

    fun toSourceMm(nx: Float, ny: Float, nz: Float): FloatArray {
        val inv = if (scale != 0f) 1f / scale else 0f
        return floatArrayOf(
            nx * inv + centerX,
            ny * inv + centerY,
            nz * inv + centerZ
        )
    }

    companion object {
        fun fromBounds(bounds: FloatArray): TransformNorm {
            require(bounds.size >= 6) { "bounds must contain at least 6 values" }
            val cx = (bounds[0] + bounds[3]) * 0.5f
            val cy = (bounds[1] + bounds[4]) * 0.5f
            val cz = (bounds[2] + bounds[5]) * 0.5f
            val dx = bounds[3] - bounds[0]
            val dy = bounds[4] - bounds[1]
            val dz = bounds[5] - bounds[2]
            val extent = max(max(dx, dy), dz).coerceAtLeast(1e-5f)
            return TransformNorm(cx, cy, cz, 1.8f / extent)
        }

        fun combineBounds(a: FloatArray, b: FloatArray): FloatArray {
            require(a.size >= 6 && b.size >= 6) { "bounds must contain at least 6 values" }
            return floatArrayOf(
                min(a[0], b[0]),
                min(a[1], b[1]),
                min(a[2], b[2]),
                max(a[3], b[3]),
                max(a[4], b[4]),
                max(a[5], b[5])
            )
        }
    }
}

data class ClipState(
    val enabled: Boolean = false,
    val axis: Int = 1,
    val fraction: Float = 0.5f,
    val inverted: Boolean = false
) {
    fun planeMm(bounds: FloatArray): Float {
        require(bounds.size >= 6) { "bounds must contain at least 6 values" }
        val a = axis.coerceIn(0, 2)
        val lo = bounds[a]
        val hi = bounds[a + 3]
        return lo + (hi - lo) * fraction.coerceIn(0f, 1f)
    }

    fun planeNormalized(bounds: FloatArray, norm: TransformNorm): Float {
        val a = axis.coerceIn(0, 2)
        val p = planeMm(bounds)
        val center = when (a) {
            0 -> norm.centerX
            1 -> norm.centerY
            else -> norm.centerZ
        }
        return (p - center) * norm.scale
    }

    fun isVisibleMm(x: Float, y: Float, z: Float, bounds: FloatArray): Boolean {
        if (!enabled) return true
        val coord = when (axis.coerceIn(0, 2)) {
            0 -> x
            1 -> y
            else -> z
        }
        val plane = planeMm(bounds)
        return if (!inverted) coord <= plane + CLIP_EPS else coord >= plane - CLIP_EPS
    }

    companion object {
        private const val CLIP_EPS = 1e-4f
    }
}

data class PickHit(
    val sourceMm: FloatArray,
    val normalized: FloatArray,
    val screenX: Float,
    val screenY: Float,
    val screenDistPx: Float
)

data class MeasurementRecord(
    val p1Mm: FloatArray,
    val p2Mm: FloatArray
) {
    val dxMm: Double get() = p2Mm[0].toDouble() - p1Mm[0].toDouble()
    val dyMm: Double get() = p2Mm[1].toDouble() - p1Mm[1].toDouble()
    val dzMm: Double get() = p2Mm[2].toDouble() - p1Mm[2].toDouble()
    val distanceMm: Double
        get() {
            val dx = dxMm
            val dy = dyMm
            val dz = dzMm
            return sqrt(dx * dx + dy * dy + dz * dz)
        }
}

object ModelPicker {
    private const val DET_EPS = 1e-12
    private const val BARY_EPS = 1e-7
    private const val INV_DET_EPS = 1e-18
    private const val CLIP_W_EPS = 1e-6

    /**
     * Projects normalized model coordinates using an OpenGL column-major 4x4 MVP matrix.
     * Returns `[screenX, screenY, ndcZ]` or `null` if behind the camera or invalid.
     */
    fun projectNormalizedToScreen(
        nx: Float,
        ny: Float,
        nz: Float,
        mvp: FloatArray,
        viewportW: Int,
        viewportH: Int
    ): FloatArray? {
        if (mvp.size < 16 || viewportW <= 0 || viewportH <= 0) return null
        val cx = mvp[0].toDouble() * nx + mvp[4].toDouble() * ny + mvp[8].toDouble() * nz + mvp[12].toDouble()
        val cy = mvp[1].toDouble() * nx + mvp[5].toDouble() * ny + mvp[9].toDouble() * nz + mvp[13].toDouble()
        val cz = mvp[2].toDouble() * nx + mvp[6].toDouble() * ny + mvp[10].toDouble() * nz + mvp[14].toDouble()
        val cw = mvp[3].toDouble() * nx + mvp[7].toDouble() * ny + mvp[11].toDouble() * nz + mvp[15].toDouble()
        if (!cw.isFinite() || cw <= CLIP_W_EPS) return null
        val ndcX = cx / cw
        val ndcY = cy / cw
        val ndcZ = cz / cw
        if (!ndcX.isFinite() || !ndcY.isFinite() || !ndcZ.isFinite()) return null
        val screenX = ((ndcX * 0.5 + 0.5) * viewportW).toFloat()
        val screenY = ((0.5 - ndcY * 0.5) * viewportH).toFloat()
        return floatArrayOf(screenX, screenY, ndcZ.toFloat())
    }

    fun pickNearest(
        geometry: Geometry,
        norm: TransformNorm,
        mvp: FloatArray,
        viewportW: Int,
        viewportH: Int,
        touchX: Float,
        touchY: Float,
        clip: ClipState = ClipState(),
        maxRadiusPx: Float = 96f
    ): PickHit? {
        if (geometry.count <= 0 || mvp.size < 16 || viewportW <= 0 || viewportH <= 0 || maxRadiusPx < 0f) {
            return null
        }
        if (geometry.mesh) {
            pickMeshExact(geometry, norm, mvp, viewportW, viewportH, touchX, touchY, clip)?.let { return it }
        }
        return pickNearestVertex(geometry, norm, mvp, viewportW, viewportH, touchX, touchY, clip, maxRadiusPx)
    }

    private fun pickMeshExact(
        geometry: Geometry,
        norm: TransformNorm,
        mvp: FloatArray,
        viewportW: Int,
        viewportH: Int,
        touchX: Float,
        touchY: Float,
        clip: ClipState
    ): PickHit? {
        val invMvp = invertMat4(mvp) ?: return null
        val ndcX = (touchX.toDouble() / viewportW.toDouble()) * 2.0 - 1.0
        val ndcY = 1.0 - (touchY.toDouble() / viewportH.toDouble()) * 2.0

        val nearPt = unproject(invMvp, ndcX, ndcY, -1.0) ?: return null
        val farPt = unproject(invMvp, ndcX, ndcY, 1.0) ?: return null

        val ox = nearPt[0]; val oy = nearPt[1]; val oz = nearPt[2]
        var dx = farPt[0] - ox
        var dy = farPt[1] - oy
        var dz = farPt[2] - oz
        val rayLen = sqrt(dx * dx + dy * dy + dz * dz)
        if (!rayLen.isFinite() || rayLen <= 1e-12) return null
        dx /= rayLen; dy /= rayLen; dz /= rayLen

        val verts = geometry.vertices
        val vertCount = geometry.count
        val indices = geometry.indices
        val faceCount = if (indices != null) indices.size / 3 else vertCount / 3
        val bounds = geometry.bounds
        val cx = norm.centerX.toDouble()
        val cy = norm.centerY.toDouble()
        val cz = norm.centerZ.toDouble()
        val sc = norm.scale.toDouble()
        val invSc = if (sc != 0.0) 1.0 / sc else 0.0

        var bestNdcZ = Double.POSITIVE_INFINITY
        var bestT = Double.POSITIVE_INFINITY
        var bestHitN: DoubleArray? = null
        var bestHitMm: FloatArray? = null
        var bestScreenX = 0f
        var bestScreenY = 0f
        var bestDistPx = 0f

        for (face in 0 until faceCount) {
            val i0: Int
            val i1: Int
            val i2: Int
            if (indices != null) {
                val base = face * 3
                i0 = indices[base]
                i1 = indices[base + 1]
                i2 = indices[base + 2]
            } else {
                val base = face * 3
                i0 = base
                i1 = base + 1
                i2 = base + 2
            }
            if (i0 !in 0 until vertCount || i1 !in 0 until vertCount || i2 !in 0 until vertCount) continue

            val o0 = i0 * 9; val o1 = i1 * 9; val o2 = i2 * 9
            val v0x = (verts[o0].toDouble() - cx) * sc
            val v0y = (verts[o0 + 1].toDouble() - cy) * sc
            val v0z = (verts[o0 + 2].toDouble() - cz) * sc
            val v1x = (verts[o1].toDouble() - cx) * sc
            val v1y = (verts[o1 + 1].toDouble() - cy) * sc
            val v1z = (verts[o1 + 2].toDouble() - cz) * sc
            val v2x = (verts[o2].toDouble() - cx) * sc
            val v2y = (verts[o2 + 1].toDouble() - cy) * sc
            val v2z = (verts[o2 + 2].toDouble() - cz) * sc

            // Two-sided Möller–Trumbore ray-triangle intersection (matches GL_CULL_FACE disabled).
            val e1x = v1x - v0x; val e1y = v1y - v0y; val e1z = v1z - v0z
            val e2x = v2x - v0x; val e2y = v2y - v0y; val e2z = v2z - v0z
            val px = dy * e2z - dz * e2y
            val py = dz * e2x - dx * e2z
            val pz = dx * e2y - dy * e2x
            val det = e1x * px + e1y * py + e1z * pz
            if (abs(det) <= DET_EPS) continue
            val invDet = 1.0 / det

            val tx = ox - v0x; val ty = oy - v0y; val tz = oz - v0z
            val u = (tx * px + ty * py + tz * pz) * invDet
            if (u < -BARY_EPS || u > 1.0 + BARY_EPS) continue

            val qx = ty * e1z - tz * e1y
            val qy = tz * e1x - tx * e1z
            val qz = tx * e1y - ty * e1x
            val v = (dx * qx + dy * qy + dz * qz) * invDet
            if (v < -BARY_EPS || u + v > 1.0 + BARY_EPS) continue

            val t = (e2x * qx + e2y * qy + e2z * qz) * invDet
            if (!t.isFinite() || t <= 1e-7 || t > rayLen) continue

            val hnx = ox + dx * t
            val hny = oy + dy * t
            val hnz = oz + dz * t
            val mmX = (hnx * invSc + cx).toFloat()
            val mmY = (hny * invSc + cy).toFloat()
            val mmZ = (hnz * invSc + cz).toFloat()
            if (!clip.isVisibleMm(mmX, mmY, mmZ, bounds)) continue

            val proj = projectNormalizedToScreen(hnx.toFloat(), hny.toFloat(), hnz.toFloat(), mvp, viewportW, viewportH)
                ?: continue
            val hitNdcZ = proj[2].toDouble()
            if (hitNdcZ < -1.0 || hitNdcZ > 1.0) continue

            if (hitNdcZ < bestNdcZ - 1e-9 || (abs(hitNdcZ - bestNdcZ) <= 1e-9 && t < bestT)) {
                bestNdcZ = hitNdcZ
                bestT = t
                bestHitN = doubleArrayOf(hnx, hny, hnz)
                bestHitMm = floatArrayOf(mmX, mmY, mmZ)
                bestScreenX = proj[0]
                bestScreenY = proj[1]
                bestDistPx = hypot(proj[0] - touchX, proj[1] - touchY)
            }
        }

        val hitN = bestHitN ?: return null
        val hitMm = bestHitMm ?: return null
        return PickHit(
            sourceMm = hitMm,
            normalized = floatArrayOf(hitN[0].toFloat(), hitN[1].toFloat(), hitN[2].toFloat()),
            screenX = bestScreenX,
            screenY = bestScreenY,
            screenDistPx = bestDistPx
        )
    }

    /**
     * Foreground-aware vertex/point picker.
     * Uses normalized depth range inside a tight cursor cone so front-facing points beat
     * occluded rear points even under steep perspective foreshortening (near=0.02, far=100).
     */
    private fun pickNearestVertex(
        geometry: Geometry,
        norm: TransformNorm,
        mvp: FloatArray,
        viewportW: Int,
        viewportH: Int,
        touchX: Float,
        touchY: Float,
        clip: ClipState,
        maxRadiusPx: Float
    ): PickHit? {
        val verts = geometry.vertices
        val count = geometry.count
        val bounds = geometry.bounds
        val m0 = mvp[0].toDouble(); val m1 = mvp[1].toDouble(); val m2 = mvp[2].toDouble(); val m3 = mvp[3].toDouble()
        val m4 = mvp[4].toDouble(); val m5 = mvp[5].toDouble(); val m6 = mvp[6].toDouble(); val m7 = mvp[7].toDouble()
        val m8 = mvp[8].toDouble(); val m9 = mvp[9].toDouble(); val m10 = mvp[10].toDouble(); val m11 = mvp[11].toDouble()
        val m12 = mvp[12].toDouble(); val m13 = mvp[13].toDouble(); val m14 = mvp[14].toDouble(); val m15 = mvp[15].toDouble()
        val cx = norm.centerX.toDouble()
        val cy = norm.centerY.toDouble()
        val cz = norm.centerZ.toDouble()
        val sc = norm.scale.toDouble()
        val coreRadius = min(maxRadiusPx, 28f)
        val coreRadiusSq = coreRadius.toDouble() * coreRadius.toDouble()
        val maxRadiusSq = maxRadiusPx.toDouble() * maxRadiusPx.toDouble()

        var minCoreZ = Double.POSITIVE_INFINITY
        var maxCoreZ = Double.NEGATIVE_INFINITY
        var hasCore = false

        var fallbackIdx = -1
        var fallbackDist = Double.POSITIVE_INFINITY
        var fallbackZ = Double.POSITIVE_INFINITY
        var fallbackSx = 0f
        var fallbackSy = 0f

        for (i in 0 until count) {
            val o = i * 9
            val sx = verts[o]; val sy = verts[o + 1]; val sz = verts[o + 2]
            if (!clip.isVisibleMm(sx, sy, sz, bounds)) continue
            val nx = (sx.toDouble() - cx) * sc
            val ny = (sy.toDouble() - cy) * sc
            val nz = (sz.toDouble() - cz) * sc
            val cw = m3 * nx + m7 * ny + m11 * nz + m15
            if (!cw.isFinite() || cw <= CLIP_W_EPS) continue
            val ndcZ = (m2 * nx + m6 * ny + m10 * nz + m14) / cw
            if (ndcZ < -1.0 || ndcZ > 1.0) continue
            val ndcX = (m0 * nx + m4 * ny + m8 * nz + m12) / cw
            val ndcY = (m1 * nx + m5 * ny + m9 * nz + m13) / cw
            val px = (ndcX * 0.5 + 0.5) * viewportW
            val py = (0.5 - ndcY * 0.5) * viewportH
            val ddx = px - touchX
            val ddy = py - touchY
            val distSq = ddx * ddx + ddy * ddy
            if (distSq > maxRadiusSq) continue

            if (distSq <= coreRadiusSq) {
                hasCore = true
                if (ndcZ < minCoreZ) minCoreZ = ndcZ
                if (ndcZ > maxCoreZ) maxCoreZ = ndcZ
            } else if (!hasCore) {
                val dist = sqrt(distSq)
                if (dist < fallbackDist - 1e-6 || (abs(dist - fallbackDist) <= 1e-6 && ndcZ < fallbackZ)) {
                    fallbackIdx = i
                    fallbackDist = dist
                    fallbackZ = ndcZ
                    fallbackSx = px.toFloat()
                    fallbackSy = py.toFloat()
                }
            }
        }

        if (hasCore) {
            val zSpan = maxCoreZ - minCoreZ
            val depthWeight = 36.0
            var bestIdx = -1
            var bestScore = Double.POSITIVE_INFINITY
            var bestDist = 0f
            var bestSx = 0f
            var bestSy = 0f

            for (i in 0 until count) {
                val o = i * 9
                val sx = verts[o]; val sy = verts[o + 1]; val sz = verts[o + 2]
                if (!clip.isVisibleMm(sx, sy, sz, bounds)) continue
                val nx = (sx.toDouble() - cx) * sc
                val ny = (sy.toDouble() - cy) * sc
                val nz = (sz.toDouble() - cz) * sc
                val cw = m3 * nx + m7 * ny + m11 * nz + m15
                if (!cw.isFinite() || cw <= CLIP_W_EPS) continue
                val ndcZ = (m2 * nx + m6 * ny + m10 * nz + m14) / cw
                if (ndcZ < -1.0 || ndcZ > 1.0) continue
                val ndcX = (m0 * nx + m4 * ny + m8 * nz + m12) / cw
                val ndcY = (m1 * nx + m5 * ny + m9 * nz + m13) / cw
                val px = (ndcX * 0.5 + 0.5) * viewportW
                val py = (0.5 - ndcY * 0.5) * viewportH
                val ddx = px - touchX
                val ddy = py - touchY
                val distSq = ddx * ddx + ddy * ddy
                if (distSq > coreRadiusSq) continue

                val dist = sqrt(distSq)
                val zNorm = if (zSpan > 1e-9) (ndcZ - minCoreZ) / zSpan else 0.0
                val score = dist + zNorm * depthWeight
                if (score < bestScore) {
                    bestScore = score
                    bestIdx = i
                    bestDist = dist.toFloat()
                    bestSx = px.toFloat()
                    bestSy = py.toFloat()
                }
            }

            if (bestIdx >= 0) {
                val o = bestIdx * 9
                val x = verts[o]; val y = verts[o + 1]; val z = verts[o + 2]
                return PickHit(
                    sourceMm = floatArrayOf(x, y, z),
                    normalized = norm.toNormalized(x, y, z),
                    screenX = bestSx,
                    screenY = bestSy,
                    screenDistPx = bestDist
                )
            }
        }

        if (fallbackIdx < 0) return null
        val o = fallbackIdx * 9
        val x = verts[o]; val y = verts[o + 1]; val z = verts[o + 2]
        return PickHit(
            sourceMm = floatArrayOf(x, y, z),
            normalized = norm.toNormalized(x, y, z),
            screenX = fallbackSx,
            screenY = fallbackSy,
            screenDistPx = fallbackDist.toFloat()
        )
    }

    private fun unproject(invMvp: DoubleArray, ndcX: Double, ndcY: Double, ndcZ: Double): DoubleArray? {
        val x = invMvp[0] * ndcX + invMvp[4] * ndcY + invMvp[8] * ndcZ + invMvp[12]
        val y = invMvp[1] * ndcX + invMvp[5] * ndcY + invMvp[9] * ndcZ + invMvp[13]
        val z = invMvp[2] * ndcX + invMvp[6] * ndcY + invMvp[10] * ndcZ + invMvp[14]
        val w = invMvp[3] * ndcX + invMvp[7] * ndcY + invMvp[11] * ndcZ + invMvp[15]
        if (!w.isFinite() || abs(w) <= 1e-12) return null
        return doubleArrayOf(x / w, y / w, z / w)
    }

    /** Exact cofactor inverse of an OpenGL column-major 4x4 matrix in Double precision. */
    fun invertMat4(m: FloatArray): DoubleArray? {
        if (m.size < 16) return null
        val a = DoubleArray(16) { m[it].toDouble() }
        val inv = DoubleArray(16)

        inv[0] = a[5] * a[10] * a[15] - a[5] * a[11] * a[14] - a[9] * a[6] * a[15] +
            a[9] * a[7] * a[14] + a[13] * a[6] * a[11] - a[13] * a[7] * a[10]
        inv[4] = -a[4] * a[10] * a[15] + a[4] * a[11] * a[14] + a[8] * a[6] * a[15] -
            a[8] * a[7] * a[14] - a[12] * a[6] * a[11] + a[12] * a[7] * a[10]
        inv[8] = a[4] * a[9] * a[15] - a[4] * a[11] * a[13] - a[8] * a[5] * a[15] +
            a[8] * a[7] * a[13] + a[12] * a[5] * a[11] - a[12] * a[7] * a[9]
        inv[12] = -a[4] * a[9] * a[14] + a[4] * a[10] * a[13] + a[8] * a[5] * a[14] -
            a[8] * a[6] * a[13] - a[12] * a[5] * a[10] + a[12] * a[6] * a[9]

        inv[1] = -a[1] * a[10] * a[15] + a[1] * a[11] * a[14] + a[9] * a[2] * a[15] -
            a[9] * a[3] * a[14] - a[13] * a[2] * a[11] + a[13] * a[3] * a[10]
        inv[5] = a[0] * a[10] * a[15] - a[0] * a[11] * a[14] - a[8] * a[2] * a[15] +
            a[8] * a[3] * a[14] + a[12] * a[2] * a[11] - a[12] * a[3] * a[10]
        inv[9] = -a[0] * a[9] * a[15] + a[0] * a[11] * a[13] + a[8] * a[1] * a[15] -
            a[8] * a[3] * a[13] - a[12] * a[1] * a[11] + a[12] * a[3] * a[9]
        inv[13] = a[0] * a[9] * a[14] - a[0] * a[10] * a[13] - a[8] * a[1] * a[14] +
            a[8] * a[2] * a[13] + a[12] * a[1] * a[10] - a[12] * a[2] * a[9]

        inv[2] = a[1] * a[6] * a[15] - a[1] * a[7] * a[14] - a[5] * a[2] * a[15] +
            a[5] * a[3] * a[14] + a[13] * a[2] * a[7] - a[13] * a[3] * a[6]
        inv[6] = -a[0] * a[6] * a[15] + a[0] * a[7] * a[14] + a[4] * a[2] * a[15] -
            a[4] * a[3] * a[14] - a[12] * a[2] * a[7] + a[12] * a[3] * a[6]
        inv[10] = a[0] * a[5] * a[15] - a[0] * a[7] * a[13] - a[4] * a[1] * a[15] +
            a[4] * a[3] * a[13] + a[12] * a[1] * a[7] - a[12] * a[3] * a[5]
        inv[14] = -a[0] * a[5] * a[14] + a[0] * a[6] * a[13] + a[4] * a[1] * a[14] -
            a[4] * a[2] * a[13] - a[12] * a[1] * a[6] + a[12] * a[2] * a[5]

        inv[3] = -a[1] * a[6] * a[11] + a[1] * a[7] * a[10] + a[5] * a[2] * a[11] -
            a[5] * a[3] * a[10] - a[9] * a[2] * a[7] + a[9] * a[3] * a[6]
        inv[7] = a[0] * a[6] * a[11] - a[0] * a[7] * a[10] - a[4] * a[2] * a[11] +
            a[4] * a[3] * a[10] + a[8] * a[2] * a[7] - a[8] * a[3] * a[6]
        inv[11] = -a[0] * a[5] * a[11] + a[0] * a[7] * a[9] + a[4] * a[1] * a[11] -
            a[4] * a[3] * a[9] - a[8] * a[1] * a[7] + a[8] * a[3] * a[5]
        inv[15] = a[0] * a[5] * a[10] - a[0] * a[6] * a[9] - a[4] * a[1] * a[10] +
            a[4] * a[2] * a[9] + a[8] * a[1] * a[6] - a[8] * a[2] * a[5]

        val det = a[0] * inv[0] + a[1] * inv[4] + a[2] * inv[8] + a[3] * inv[12]
        if (!det.isFinite() || abs(det) <= INV_DET_EPS) return null
        val invDet = 1.0 / det
        for (i in 0 until 16) inv[i] *= invDet
        return inv
    }
}
