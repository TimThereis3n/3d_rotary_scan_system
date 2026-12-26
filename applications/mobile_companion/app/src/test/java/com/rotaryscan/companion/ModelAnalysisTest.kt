package com.rotaryscan.companion

import org.junit.Assert.*
import org.junit.Test

class ModelAnalysisTest {
    private fun packVertices(points: List<FloatArray>): FloatArray {
        val out = FloatArray(points.size * 9)
        for (i in points.indices) {
            out[i * 9] = points[i][0]
            out[i * 9 + 1] = points[i][1]
            out[i * 9 + 2] = points[i][2]
            out[i * 9 + 3] = 0.5f
            out[i * 9 + 4] = 0.8f
            out[i * 9 + 5] = 0.7f
            out[i * 9 + 8] = 1f
        }
        return out
    }

    private fun computeBounds(points: List<FloatArray>): FloatArray {
        val bounds = floatArrayOf(
            Float.POSITIVE_INFINITY, Float.POSITIVE_INFINITY, Float.POSITIVE_INFINITY,
            Float.NEGATIVE_INFINITY, Float.NEGATIVE_INFINITY, Float.NEGATIVE_INFINITY
        )
        for (p in points) {
            for (a in 0..2) {
                if (p[a] < bounds[a]) bounds[a] = p[a]
                if (p[a] > bounds[a + 3]) bounds[a + 3] = p[a]
            }
        }
        return bounds
    }

    private fun cubeCorners(ox: Float = 0f, oy: Float = 0f, oz: Float = 0f, s: Float = 10f): List<FloatArray> = listOf(
        floatArrayOf(ox, oy, oz),             // 0: ---
        floatArrayOf(ox + s, oy, oz),         // 1: +--
        floatArrayOf(ox + s, oy + s, oz),     // 2: ++-
        floatArrayOf(ox, oy + s, oz),         // 3: -+-
        floatArrayOf(ox, oy, oz + s),         // 4: --+
        floatArrayOf(ox + s, oy, oz + s),     // 5: +-+
        floatArrayOf(ox + s, oy + s, oz + s), // 6: +++
        floatArrayOf(ox, oy + s, oz + s)      // 7: -++
    )

    // Outward-facing CCW triangle indices for cube corners above.
    private val cubeFaces = intArrayOf(
        // -Z face (z = 0)
        0, 2, 1, 0, 3, 2,
        // +Z face (z = s)
        4, 5, 6, 4, 6, 7,
        // -Y face (y = 0)
        0, 1, 5, 0, 5, 4,
        // +Y face (y = s)
        3, 6, 2, 3, 7, 6,
        // -X face (x = 0)
        0, 4, 7, 0, 7, 3,
        // +X face (x = s)
        1, 2, 6, 1, 6, 5
    )

    @Test fun indexedWatertightCubeMatchesExactMetrology() {
        val corners = cubeCorners()
        val geom = Geometry(packVertices(corners), mesh = true, 8, 12, computeBounds(corners), cubeFaces)
        val report = MeshAnalyzer.analyze(geom)

        assertTrue(report.watertight)
        assertEquals(8, report.vertexCount)
        assertEquals(12, report.faceCount)
        assertEquals(18, report.uniqueEdgeCount)
        assertEquals(0, report.boundaryEdgeCount)
        assertEquals(0, report.nonManifoldEdgeCount)
        assertEquals(0, report.holeLoopCount)
        assertEquals(600.0, report.surfaceAreaMm2, 1e-4)
        assertEquals(6.0, report.surfaceAreaCm2, 1e-6)
        assertEquals(1000.0, report.volumeMm3!!, 1e-3)
        assertEquals(1.0, report.volumeCm3!!, 1e-6)
        assertEquals(1.24, report.estimatedPlaGrams!!, 1e-5)
        assertEquals(0, report.boundaryLineSegments.size)
        assertEquals(0, report.nonManifoldLineSegments.size)
        assertTrue(report.statusHeadline.contains("水密"))
    }

    @Test fun unweldedStlCubeWeldsSharedVerticesCleanly() {
        val corners = cubeCorners()
        val expanded = cubeFaces.map { corners[it] }
        val geom = Geometry(packVertices(expanded), mesh = true, expanded.size, 12, computeBounds(expanded), null)
        val report = MeshAnalyzer.analyze(geom)

        assertTrue(report.watertight)
        assertEquals(8, report.vertexCount)
        assertEquals(12, report.faceCount)
        assertEquals(18, report.uniqueEdgeCount)
        assertEquals(0, report.boundaryEdgeCount)
        assertEquals(0, report.nonManifoldEdgeCount)
        assertEquals(0, report.holeLoopCount)
        assertEquals(600.0, report.surfaceAreaMm2, 1e-4)
        assertEquals(1000.0, report.volumeMm3!!, 1e-3)
        assertEquals(1.24, report.estimatedPlaGrams!!, 1e-5)
    }

    @Test fun translatedCubeFarFromOriginRemainsNumericallyStable() {
        val corners = cubeCorners(ox = 100_000f, oy = -50_000f, oz = 250_000f, s = 10f)
        val geom = Geometry(packVertices(corners), mesh = true, 8, 12, computeBounds(corners), cubeFaces)
        val report = MeshAnalyzer.analyze(geom)

        assertTrue(report.watertight)
        assertEquals(600.0, report.surfaceAreaMm2, 1e-2)
        assertEquals(1000.0, report.volumeMm3!!, 1e-1)
    }

    @Test fun openTopCubeDetectsOneHoleLoopAndFourBoundaryEdges() {
        val corners = cubeCorners()
        // Drop the +Y face (indices 18..23).
        val openFaces = cubeFaces.copyOfRange(0, 18) + cubeFaces.copyOfRange(24, 36)
        val geom = Geometry(packVertices(corners), mesh = true, 8, 10, computeBounds(corners), openFaces)
        val report = MeshAnalyzer.analyze(geom)

        assertFalse(report.watertight)
        assertEquals(10, report.faceCount)
        assertEquals(4, report.boundaryEdgeCount)
        assertEquals(0, report.nonManifoldEdgeCount)
        assertEquals(1, report.holeLoopCount)
        assertEquals(500.0, report.surfaceAreaMm2, 1e-4)
        assertNull(report.volumeMm3)
        assertNull(report.estimatedPlaGrams)
        assertEquals(4 * 6, report.boundaryLineSegments.size)
        assertEquals(0, report.nonManifoldLineSegments.size)
        assertTrue(report.statusHeadline.contains("1"))
    }

    @Test fun openTopAndBottomCubeDetectsTwoSeparateHoleLoops() {
        val corners = cubeCorners()
        // Keep only the 4 side walls: -Z (0..5), +Z (6..11), -X (24..29), +X (30..35).
        val tubeFaces = intArrayOf(
            0, 2, 1, 0, 3, 2,
            4, 5, 6, 4, 6, 7,
            0, 4, 7, 0, 7, 3,
            1, 2, 6, 1, 6, 5
        )
        val geom = Geometry(packVertices(corners), mesh = true, 8, 8, computeBounds(corners), tubeFaces)
        val report = MeshAnalyzer.analyze(geom)

        assertFalse(report.watertight)
        assertEquals(8, report.boundaryEdgeCount)
        assertEquals(2, report.holeLoopCount)
        assertEquals(400.0, report.surfaceAreaMm2, 1e-4)
        assertNull(report.volumeMm3)
    }

    @Test fun threeTrianglesSharingOneEdgeDetectNonManifoldEdge() {
        val pts = listOf(
            floatArrayOf(0f, 0f, 0f),  // 0 (shared edge start)
            floatArrayOf(10f, 0f, 0f), // 1 (shared edge end)
            floatArrayOf(0f, 10f, 0f), // 2
            floatArrayOf(0f, -10f, 0f),// 3
            floatArrayOf(0f, 0f, 10f)  // 4
        )
        val indices = intArrayOf(
            0, 1, 2,
            0, 1, 3,
            0, 1, 4
        )
        val geom = Geometry(packVertices(pts), mesh = true, pts.size, 3, computeBounds(pts), indices)
        val report = MeshAnalyzer.analyze(geom)

        assertFalse(report.watertight)
        assertEquals(3, report.faceCount)
        assertEquals(1, report.nonManifoldEdgeCount)
        assertEquals(6, report.boundaryEdgeCount)
        assertEquals(6, report.nonManifoldLineSegments.size)
        assertNull(report.volumeMm3)
        assertTrue(report.statusHeadline.contains("非流形"))
    }

    @Test fun degenerateTrianglesAndPointCloudsAreHandledSafely() {
        val pts = listOf(
            floatArrayOf(0f, 0f, 0f),
            floatArrayOf(5f, 0f, 0f),
            floatArrayOf(10f, 0f, 0f)
        )
        val degMesh = Geometry(packVertices(pts), mesh = true, 3, 1, computeBounds(pts), intArrayOf(0, 1, 2))
        val degReport = MeshAnalyzer.analyze(degMesh)
        assertFalse(degReport.watertight)
        assertEquals(0, degReport.faceCount)

        val cloud = Geometry(packVertices(pts), mesh = false, 3, 0, computeBounds(pts), null)
        val cloudReport = MeshAnalyzer.analyze(cloud)
        assertFalse(cloudReport.watertight)
        assertEquals(0, cloudReport.faceCount)
    }
}
