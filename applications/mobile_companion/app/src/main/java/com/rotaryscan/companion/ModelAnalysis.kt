package com.rotaryscan.companion

import java.util.ArrayDeque
import kotlin.math.abs
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToLong
import kotlin.math.sqrt

data class MeshHealthReport(
    val vertexCount: Int,
    val faceCount: Int,
    val uniqueEdgeCount: Int,
    val boundaryEdgeCount: Int,
    val nonManifoldEdgeCount: Int,
    val holeLoopCount: Int,
    val watertight: Boolean,
    val surfaceAreaMm2: Double,
    val volumeMm3: Double?,
    val estimatedPlaGrams: Double?,
    val boundaryLineSegments: FloatArray,
    val nonManifoldLineSegments: FloatArray
) {
    val surfaceAreaCm2: Double get() = surfaceAreaMm2 / 100.0
    val volumeCm3: Double? get() = volumeMm3?.div(1000.0)
    val statusHeadline: String
        get() = when {
            faceCount == 0 -> "空网格 · 无有效三角面"
            watertight -> "水密闭合 · 适合 3D 打印"
            nonManifoldEdgeCount > 0 && holeLoopCount > 0 ->
                "存在 $holeLoopCount 处开放破洞与 $nonManifoldEdgeCount 条非流形边"
            nonManifoldEdgeCount > 0 -> "存在 $nonManifoldEdgeCount 条非流形边"
            holeLoopCount > 0 -> "存在 $holeLoopCount 处开放破洞"
            boundaryEdgeCount > 0 -> "存在 $boundaryEdgeCount 条开放边界边"
            else -> "网格拓扑异常"
        }
}

object MeshAnalyzer {
    const val PLA_DENSITY_G_PER_CM3: Double = 1.24

    // 0.0005 mm welding grid reliably pairs coincident STL vertices without collapsing real detail.
    private const val WELD_INV_STEP = 2000.0
    private const val DEGENERATE_DOUBLE_AREA_EPS = 1e-12
    private const val MAX_OVERLAY_SEGMENTS = 60_000

    fun analyze(geometry: Geometry): MeshHealthReport {
        val rawVertexCount = geometry.count
        if (!geometry.mesh || rawVertexCount == 0) {
            return emptyReport(rawVertexCount)
        }

        val verts = geometry.vertices
        val indices = geometry.indices
        val rawFaceCount = if (indices != null) indices.size / 3 else rawVertexCount / 3
        if (rawFaceCount <= 0) {
            return emptyReport(rawVertexCount)
        }

        val weldMap = VertexWeldMap(max(16, min(rawVertexCount, 1_048_576)))
        val ref = computeReferenceCenter(geometry, verts, rawVertexCount)
        val refX = ref[0]
        val refY = ref[1]
        val refZ = ref[2]

        val edgeCounts = LongIntMap(max(32, min(rawFaceCount * 2, 1_572_864)))
        var validFaceCount = 0
        var surfaceAreaMm2 = 0.0
        var signedVolume6 = 0.0

        for (face in 0 until rawFaceCount) {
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
            if (i0 !in 0 until rawVertexCount || i1 !in 0 until rawVertexCount || i2 !in 0 until rawVertexCount) {
                continue
            }

            val o0 = i0 * 9
            val o1 = i1 * 9
            val o2 = i2 * 9
            val x0 = verts[o0].toDouble(); val y0 = verts[o0 + 1].toDouble(); val z0 = verts[o0 + 2].toDouble()
            val x1 = verts[o1].toDouble(); val y1 = verts[o1 + 1].toDouble(); val z1 = verts[o1 + 2].toDouble()
            val x2 = verts[o2].toDouble(); val y2 = verts[o2 + 1].toDouble(); val z2 = verts[o2 + 2].toDouble()
            if (!x0.isFinite() || !y0.isFinite() || !z0.isFinite() ||
                !x1.isFinite() || !y1.isFinite() || !z1.isFinite() ||
                !x2.isFinite() || !y2.isFinite() || !z2.isFinite()
            ) {
                continue
            }

            val w0 = weldMap.getOrPut(x0, y0, z0)
            val w1 = weldMap.getOrPut(x1, y1, z1)
            val w2 = weldMap.getOrPut(x2, y2, z2)
            if (w0 == w1 || w1 == w2 || w0 == w2) continue

            val e1x = x1 - x0; val e1y = y1 - y0; val e1z = z1 - z0
            val e2x = x2 - x0; val e2y = y2 - y0; val e2z = z2 - z0
            val nx = e1y * e2z - e1z * e2y
            val ny = e1z * e2x - e1x * e2z
            val nz = e1x * e2y - e1y * e2x
            val doubleArea = sqrt(nx * nx + ny * ny + nz * nz)
            if (!doubleArea.isFinite() || doubleArea <= DEGENERATE_DOUBLE_AREA_EPS) continue

            validFaceCount++
            surfaceAreaMm2 += 0.5 * doubleArea

            // Shift coordinates to reference center before cross/dot for stability far from origin.
            val ax = x0 - refX; val ay = y0 - refY; val az = z0 - refZ
            val bx = x1 - refX; val by = y1 - refY; val bz = z1 - refZ
            val cx = x2 - refX; val cy = y2 - refY; val cz = z2 - refZ
            val bcx = by * cz - bz * cy
            val bcy = bz * cx - bx * cz
            val bcz = bx * cy - by * cx
            signedVolume6 += ax * bcx + ay * bcy + az * bcz

            edgeCounts.increment(edgeKey(w0, w1))
            edgeCounts.increment(edgeKey(w1, w2))
            edgeCounts.increment(edgeKey(w2, w0))
        }

        val uniqueVertexCount = weldMap.size
        var uniqueEdgeCount = 0
        var boundaryEdgeCount = 0
        var nonManifoldEdgeCount = 0

        val boundaryBuf = FloatSegmentBuffer(MAX_OVERLAY_SEGMENTS)
        val nonManifoldBuf = FloatSegmentBuffer(MAX_OVERLAY_SEGMENTS)
        val boundaryAdj = HashMap<Int, MutableList<Int>>()

        val coords = weldMap.coords
        edgeCounts.forEach { key, count ->
            uniqueEdgeCount++
            val u = (key ushr 32).toInt()
            val v = (key and 0xffffffffL).toInt()
            if (count == 1) {
                boundaryEdgeCount++
                boundaryBuf.add(coords, u, v)
                boundaryAdj.getOrPut(u) { ArrayList(2) }.add(v)
                boundaryAdj.getOrPut(v) { ArrayList(2) }.add(u)
            } else if (count > 2) {
                nonManifoldEdgeCount++
                nonManifoldBuf.add(coords, u, v)
            }
        }

        val holeLoopCount = countConnectedComponents(boundaryAdj)
        val watertight = validFaceCount > 0 && boundaryEdgeCount == 0 && nonManifoldEdgeCount == 0
        val volumeMm3 = if (watertight) abs(signedVolume6) / 6.0 else null
        val estimatedPlaGrams = volumeMm3?.let { (it / 1000.0) * PLA_DENSITY_G_PER_CM3 }

        return MeshHealthReport(
            vertexCount = uniqueVertexCount,
            faceCount = validFaceCount,
            uniqueEdgeCount = uniqueEdgeCount,
            boundaryEdgeCount = boundaryEdgeCount,
            nonManifoldEdgeCount = nonManifoldEdgeCount,
            holeLoopCount = holeLoopCount,
            watertight = watertight,
            surfaceAreaMm2 = surfaceAreaMm2,
            volumeMm3 = volumeMm3,
            estimatedPlaGrams = estimatedPlaGrams,
            boundaryLineSegments = boundaryBuf.toArray(),
            nonManifoldLineSegments = nonManifoldBuf.toArray()
        )
    }

    private fun emptyReport(vertexCount: Int): MeshHealthReport = MeshHealthReport(
        vertexCount = vertexCount,
        faceCount = 0,
        uniqueEdgeCount = 0,
        boundaryEdgeCount = 0,
        nonManifoldEdgeCount = 0,
        holeLoopCount = 0,
        watertight = false,
        surfaceAreaMm2 = 0.0,
        volumeMm3 = null,
        estimatedPlaGrams = null,
        boundaryLineSegments = FloatArray(0),
        nonManifoldLineSegments = FloatArray(0)
    )

    private fun computeReferenceCenter(geometry: Geometry, verts: FloatArray, count: Int): DoubleArray {
        val b = geometry.bounds
        if (b.size >= 6 && b.all { it.isFinite() }) {
            return doubleArrayOf(
                (b[0].toDouble() + b[3].toDouble()) * 0.5,
                (b[1].toDouble() + b[4].toDouble()) * 0.5,
                (b[2].toDouble() + b[5].toDouble()) * 0.5
            )
        }
        var sx = 0.0; var sy = 0.0; var sz = 0.0; var n = 0
        for (i in 0 until count) {
            val o = i * 9
            val x = verts[o].toDouble(); val y = verts[o + 1].toDouble(); val z = verts[o + 2].toDouble()
            if (x.isFinite() && y.isFinite() && z.isFinite()) {
                sx += x; sy += y; sz += z; n++
            }
        }
        return if (n > 0) doubleArrayOf(sx / n, sy / n, sz / n) else doubleArrayOf(0.0, 0.0, 0.0)
    }

    private fun edgeKey(a: Int, b: Int): Long {
        val u = if (a < b) a else b
        val v = if (a < b) b else a
        return (u.toLong() shl 32) or (v.toLong() and 0xffffffffL)
    }

    private fun countConnectedComponents(adj: Map<Int, List<Int>>): Int {
        if (adj.isEmpty()) return 0
        val visited = HashSet<Int>(adj.size * 2)
        val queue = ArrayDeque<Int>()
        var components = 0
        for (start in adj.keys) {
            if (!visited.add(start)) continue
            components++
            queue.addLast(start)
            while (queue.isNotEmpty()) {
                val cur = queue.removeFirst()
                val neighbors = adj[cur] ?: continue
                for (next in neighbors) {
                    if (visited.add(next)) queue.addLast(next)
                }
            }
        }
        return components
    }

    private class FloatSegmentBuffer(private val maxSegments: Int) {
        private var data = FloatArray(0)
        private var usedFloats = 0
        private var segmentCount = 0

        fun add(coords: FloatArray, u: Int, v: Int) {
            if (segmentCount >= maxSegments) return
            if (usedFloats + 6 > data.size) {
                val nextSize = max(96, min(maxSegments * 6, data.size * 2))
                data = data.copyOf(nextSize)
            }
            val uo = u * 3
            val vo = v * 3
            data[usedFloats] = coords[uo]
            data[usedFloats + 1] = coords[uo + 1]
            data[usedFloats + 2] = coords[uo + 2]
            data[usedFloats + 3] = coords[vo]
            data[usedFloats + 4] = coords[vo + 1]
            data[usedFloats + 5] = coords[vo + 2]
            usedFloats += 6
            segmentCount++
        }

        fun toArray(): FloatArray = if (usedFloats == data.size) data else data.copyOf(usedFloats)
    }

    /** Open-addressing spatial weld map keyed by quantized millimeter coordinates (no boxing). */
    private class VertexWeldMap(expectedEntries: Int) {
        private var mask = tableSize(expectedEntries) - 1
        private var slots = IntArray(mask + 1) { -1 }
        private var qx = LongArray(max(16, expectedEntries))
        private var qy = LongArray(max(16, expectedEntries))
        private var qz = LongArray(max(16, expectedEntries))
        var coords = FloatArray(max(16, expectedEntries) * 3)
            private set
        var size = 0
            private set

        fun getOrPut(x: Double, y: Double, z: Double): Int {
            val gx = quantize(x)
            val gy = quantize(y)
            val gz = quantize(z)
            var idx = hash(gx, gy, gz) and mask
            while (true) {
                val id = slots[idx]
                if (id == -1) break
                if (qx[id] == gx && qy[id] == gy && qz[id] == gz) return id
                idx = (idx + 1) and mask
            }
            if ((size + 1) * 10 >= slots.size * 6) rehash()
            val newId = size++
            if (newId >= qx.size) {
                val nextCap = qx.size * 2
                qx = qx.copyOf(nextCap)
                qy = qy.copyOf(nextCap)
                qz = qz.copyOf(nextCap)
                coords = coords.copyOf(nextCap * 3)
            }
            qx[newId] = gx
            qy[newId] = gy
            qz[newId] = gz
            val co = newId * 3
            coords[co] = x.toFloat()
            coords[co + 1] = y.toFloat()
            coords[co + 2] = z.toFloat()
            var insertIdx = hash(gx, gy, gz) and mask
            while (slots[insertIdx] != -1) insertIdx = (insertIdx + 1) and mask
            slots[insertIdx] = newId
            return newId
        }

        private fun rehash() {
            val nextSize = slots.size * 2
            val nextMask = nextSize - 1
            val nextSlots = IntArray(nextSize) { -1 }
            for (id in 0 until size) {
                var idx = hash(qx[id], qy[id], qz[id]) and nextMask
                while (nextSlots[idx] != -1) idx = (idx + 1) and nextMask
                nextSlots[idx] = id
            }
            slots = nextSlots
            mask = nextMask
        }

        private fun quantize(value: Double): Long =
            (value * WELD_INV_STEP).coerceIn(-4.5e15, 4.5e15).roundToLong()

        private fun hash(x: Long, y: Long, z: Long): Int {
            var h = x * -7046029254386353131L xor
                (y * -4417276706812531889L) xor
                (z * 1609587929392839161L)
            h = (h xor (h ushr 30)) * -4658895280553007687L
            h = (h xor (h ushr 27)) * -7723592293110705685L
            return (h xor (h ushr 31)).toInt()
        }
    }

    /** Open-addressing primitive Long -> Int counter map (sentinel key = -1L). */
    private class LongIntMap(expectedEntries: Int) {
        private var mask = tableSize(expectedEntries) - 1
        private var keys = LongArray(mask + 1) { EMPTY_KEY }
        private var values = IntArray(mask + 1)
        private var size = 0

        fun increment(key: Long) {
            if ((size + 1) * 10 >= keys.size * 6) rehash()
            var idx = mix(key) and mask
            while (true) {
                val cur = keys[idx]
                if (cur == EMPTY_KEY) {
                    keys[idx] = key
                    values[idx] = 1
                    size++
                    return
                }
                if (cur == key) {
                    values[idx]++
                    return
                }
                idx = (idx + 1) and mask
            }
        }

        inline fun forEach(action: (key: Long, count: Int) -> Unit) {
            for (i in keys.indices) {
                val k = keys[i]
                if (k != EMPTY_KEY) action(k, values[i])
            }
        }

        private fun rehash() {
            val nextSize = keys.size * 2
            val nextMask = nextSize - 1
            val nextKeys = LongArray(nextSize) { EMPTY_KEY }
            val nextValues = IntArray(nextSize)
            for (i in keys.indices) {
                val k = keys[i]
                if (k == EMPTY_KEY) continue
                var idx = mix(k) and nextMask
                while (nextKeys[idx] != EMPTY_KEY) idx = (idx + 1) and nextMask
                nextKeys[idx] = k
                nextValues[idx] = values[i]
            }
            keys = nextKeys
            values = nextValues
            mask = nextMask
        }

        private fun mix(key: Long): Int {
            var h = key
            h = (h xor (h ushr 30)) * -4658895280553007687L
            h = (h xor (h ushr 27)) * -7723592293110705685L
            return (h xor (h ushr 31)).toInt()
        }

        companion object {
            private const val EMPTY_KEY = -1L
        }
    }

    private fun tableSize(expected: Int): Int {
        var cap = 16
        val target = max(16, (expected * 10L / 6L).coerceAtMost(1 shl 24).toInt())
        while (cap < target) cap = cap shl 1
        return cap
    }
}
