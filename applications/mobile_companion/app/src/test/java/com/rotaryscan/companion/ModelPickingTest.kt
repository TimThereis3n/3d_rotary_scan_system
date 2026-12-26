package com.rotaryscan.companion

import org.junit.Assert.*
import org.junit.Test
import kotlin.math.abs
import kotlin.math.tan

class ModelPickingTest {
    private fun packPoints(points: List<FloatArray>): FloatArray {
        val out = FloatArray(points.size * 9)
        for (i in points.indices) {
            out[i * 9] = points[i][0]
            out[i * 9 + 1] = points[i][1]
            out[i * 9 + 2] = points[i][2]
            out[i * 9 + 8] = 1f
        }
        return out
    }

    private fun perspectiveM(fovDeg: Float, aspect: Float, near: Float, far: Float): FloatArray {
        val f = (1.0 / tan(Math.toRadians(fovDeg.toDouble() * 0.5))).toFloat()
        val m = FloatArray(16)
        m[0] = f / aspect
        m[5] = f
        m[10] = (far + near) / (near - far)
        m[11] = -1f
        m[14] = (2f * far * near) / (near - far)
        return m
    }

    private fun translateM(tx: Float, ty: Float, tz: Float): FloatArray = floatArrayOf(
        1f, 0f, 0f, 0f,
        0f, 1f, 0f, 0f,
        0f, 0f, 1f, 0f,
        tx, ty, tz, 1f
    )

    private fun multiplyMM(a: FloatArray, b: FloatArray): FloatArray {
        val out = FloatArray(16)
        for (col in 0..3) {
            for (row in 0..3) {
                var sum = 0f
                for (k in 0..3) sum += a[k * 4 + row] * b[col * 4 + k]
                out[col * 4 + row] = sum
            }
        }
        return out
    }

    private fun cameraMvp(eyeZ: Float = 3.5f, aspect: Float = 1f): FloatArray {
        val proj = perspectiveM(42f, aspect, 0.02f, 100f)
        val view = translateM(0f, 0f, -eyeZ)
        return multiplyMM(proj, view)
    }

    @Test fun transformNormRoundTripsAndCombinesBounds() {
        val bounds = floatArrayOf(-10f, 20f, 0f, 30f, 60f, 20f)
        val norm = TransformNorm.fromBounds(bounds)
        assertEquals(10f, norm.centerX, 1e-5f)
        assertEquals(40f, norm.centerY, 1e-5f)
        assertEquals(10f, norm.centerZ, 1e-5f)
        assertEquals(1.8f / 40f, norm.scale, 1e-6f)

        val n = norm.toNormalized(30f, 60f, 20f)
        assertEquals(0.9f, n[0], 1e-5f)
        assertEquals(0.9f, n[1], 1e-5f)
        assertEquals(0.45f, n[2], 1e-5f)

        val back = norm.toSourceMm(n[0], n[1], n[2])
        assertArrayEquals(floatArrayOf(30f, 60f, 20f), back, 1e-4f)

        val combined = TransformNorm.combineBounds(
            floatArrayOf(-5f, 0f, 10f, 5f, 10f, 20f),
            floatArrayOf(-2f, -4f, 5f, 12f, 8f, 15f)
        )
        assertArrayEquals(floatArrayOf(-5f, -4f, 5f, 12f, 10f, 20f), combined, 0f)
    }

    @Test fun clipStateHandlesDisabledNormalInvertedAndNormalizedPlane() {
        val bounds = floatArrayOf(0f, 0f, 0f, 10f, 20f, 30f)
        val norm = TransformNorm.fromBounds(bounds)

        val disabled = ClipState(enabled = false, axis = 1, fraction = 0.25f)
        assertTrue(disabled.isVisibleMm(0f, 20f, 0f, bounds))

        val normal = ClipState(enabled = true, axis = 1, fraction = 0.5f, inverted = false)
        assertEquals(10f, normal.planeMm(bounds), 1e-5f)
        assertEquals(0f, normal.planeNormalized(bounds, norm), 1e-5f)
        assertTrue(normal.isVisibleMm(0f, 10f, 0f, bounds))
        assertFalse(normal.isVisibleMm(0f, 10.5f, 0f, bounds))

        val inverted = ClipState(enabled = true, axis = 2, fraction = 1.5f, inverted = true)
        assertEquals(30f, inverted.planeMm(bounds), 1e-5f)
        assertTrue(inverted.isVisibleMm(0f, 0f, 30f, bounds))
        assertFalse(inverted.isVisibleMm(0f, 0f, 29f, bounds))
    }

    @Test fun measurementRecordComputesDeltasAndDistance() {
        val record = MeasurementRecord(
            p1Mm = floatArrayOf(1f, 2f, 3f),
            p2Mm = floatArrayOf(4f, 6f, 15f)
        )
        assertEquals(3.0, record.dxMm, 1e-6)
        assertEquals(4.0, record.dyMm, 1e-6)
        assertEquals(12.0, record.dzMm, 1e-6)
        assertEquals(13.0, record.distanceMm, 1e-6)
    }

    @Test fun invertMat4MatchesIdentityProduct() {
        val mvp = cameraMvp(eyeZ = 3.5f, aspect = 1.5f)
        val inv = ModelPicker.invertMat4(mvp)!!
        for (row in 0..3) {
            for (col in 0..3) {
                var sum = 0.0
                for (k in 0..3) sum += mvp[k * 4 + row].toDouble() * inv[col * 4 + k]
                val expected = if (row == col) 1.0 else 0.0
                assertTrue("entry ($row,$col) = $sum", abs(sum - expected) < 1e-5)
            }
        }
    }

    @Test fun projectNormalizedToScreenMapsCenterAndRejectsBehindCamera() {
        val mvp = cameraMvp(eyeZ = 3.5f, aspect = 1f)
        val center = ModelPicker.projectNormalizedToScreen(0f, 0f, 0f, mvp, 1000, 800)!!
        assertEquals(500f, center[0], 1e-3f)
        assertEquals(400f, center[1], 1e-3f)
        assertTrue(center[2] in -1f..1f)

        val behind = ModelPicker.projectNormalizedToScreen(0f, 0f, 10f, mvp, 1000, 800)
        assertNull(behind)
    }

    @Test fun pointPickingPrefersForegroundPointOverRearPointAndRespectsClip() {
        val bounds = floatArrayOf(-10f, -10f, -10f, 10f, 10f, 10f)
        val norm = TransformNorm.fromBounds(bounds)
        val mvp = cameraMvp(eyeZ = 3.5f, aspect = 1f)
        val pts = listOf(
            floatArrayOf(0.02f, 0f, 10f),  // Front face (slightly off center)
            floatArrayOf(0f, 0f, -10f)     // Rear face (dead center)
        )
        val cloud = Geometry(packPoints(pts), mesh = false, pts.size, 0, bounds)

        val hitFront = ModelPicker.pickNearest(cloud, norm, mvp, 1000, 1000, 500f, 500f)!!
        assertEquals(10f, hitFront.sourceMm[2], 1e-4f)

        // Clip away z > 0 so only rear point remains visible.
        val clip = ClipState(enabled = true, axis = 2, fraction = 0.5f, inverted = false)
        val hitRear = ModelPicker.pickNearest(cloud, norm, mvp, 1000, 1000, 500f, 500f, clip = clip)!!
        assertEquals(-10f, hitRear.sourceMm[2], 1e-4f)
    }

    @Test fun meshPickingUsesExactMollerTrumboreIntersection() {
        val bounds = floatArrayOf(-10f, -10f, -10f, 10f, 10f, 10f)
        val norm = TransformNorm.fromBounds(bounds)
        val mvp = cameraMvp(eyeZ = 3.5f, aspect = 1f)

        // Two parallel quad slabs at z = +5 mm (front) and z = -5 mm (back).
        val verts = listOf(
            // Front quad (z = +5)
            floatArrayOf(-10f, -10f, 5f), floatArrayOf(10f, -10f, 5f), floatArrayOf(10f, 10f, 5f),
            floatArrayOf(-10f, -10f, 5f), floatArrayOf(10f, 10f, 5f), floatArrayOf(-10f, 10f, 5f),
            // Back quad (z = -5)
            floatArrayOf(-10f, -10f, -5f), floatArrayOf(10f, -10f, -5f), floatArrayOf(10f, 10f, -5f),
            floatArrayOf(-10f, -10f, -5f), floatArrayOf(10f, 10f, -5f), floatArrayOf(-10f, 10f, -5f)
        )
        val nonIndexedMesh = Geometry(packPoints(verts), mesh = true, verts.size, 4, bounds, null)

        val frontHit = ModelPicker.pickNearest(nonIndexedMesh, norm, mvp, 1000, 1000, 500f, 500f)!!
        assertEquals(0f, frontHit.sourceMm[0], 1e-2f)
        assertEquals(0f, frontHit.sourceMm[1], 1e-2f)
        assertEquals(5f, frontHit.sourceMm[2], 1e-2f)

        // Project a known off-center point (3, -2, 5) and verify exact inverse recovery.
        val nTarget = norm.toNormalized(3f, -2f, 5f)
        val screen = ModelPicker.projectNormalizedToScreen(nTarget[0], nTarget[1], nTarget[2], mvp, 1000, 1000)!!
        val offCenterHit = ModelPicker.pickNearest(nonIndexedMesh, norm, mvp, 1000, 1000, screen[0], screen[1])!!
        assertEquals(3f, offCenterHit.sourceMm[0], 0.05f)
        assertEquals(-2f, offCenterHit.sourceMm[1], 0.05f)
        assertEquals(5f, offCenterHit.sourceMm[2], 0.05f)

        // Clip away front slab (keep z <= 0) -> ray hits exact back slab at z = -5 mm.
        val clip = ClipState(enabled = true, axis = 2, fraction = 0.5f, inverted = false)
        val backHit = ModelPicker.pickNearest(nonIndexedMesh, norm, mvp, 1000, 1000, 500f, 500f, clip = clip)!!
        assertEquals(0f, backHit.sourceMm[0], 1e-2f)
        assertEquals(0f, backHit.sourceMm[1], 1e-2f)
        assertEquals(-5f, backHit.sourceMm[2], 1e-2f)
    }

    @Test fun indexedMeshPickingFallsBackToNearestVertexOutsideTriangle() {
        val bounds = floatArrayOf(0f, 0f, 0f, 10f, 10f, 0f)
        val norm = TransformNorm.fromBounds(bounds)
        val mvp = cameraMvp(eyeZ = 3.5f, aspect = 1f)
        val pts = listOf(
            floatArrayOf(0f, 0f, 0f),
            floatArrayOf(10f, 0f, 0f),
            floatArrayOf(0f, 10f, 0f)
        )
        val mesh = Geometry(packPoints(pts), mesh = true, 3, 1, bounds, intArrayOf(0, 1, 2))
        val cornerN = norm.toNormalized(10f, 0f, 0f)
        val cornerPx = ModelPicker.projectNormalizedToScreen(cornerN[0], cornerN[1], cornerN[2], mvp, 1000, 1000)!!

        // Touch 12 px to the right of corner (10, 0, 0), completely outside the triangle.
        val hit = ModelPicker.pickNearest(mesh, norm, mvp, 1000, 1000, cornerPx[0] + 12f, cornerPx[1])!!
        assertEquals(10f, hit.sourceMm[0], 1e-3f)
        assertEquals(0f, hit.sourceMm[1], 1e-3f)
        assertEquals(0f, hit.sourceMm[2], 1e-3f)
    }
}
