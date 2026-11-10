#include "cloud_cleanup.h"

#include <Eigen/Eigenvalues>
#include <QFileInfo>
#include <QSaveFile>
#include <QTemporaryFile>
#include <QtEndian>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <optional>
#include <random>
#include <stdexcept>
#include <unordered_map>
#include <vector>

namespace {
struct Cell {
    int x, y, z;
    bool operator==(const Cell& other) const {
        return x == other.x && y == other.y && z == other.z;
    }
};

struct CellHash {
    size_t operator()(const Cell& c) const noexcept {
        return (size_t(quint32(c.x)) * 73856093u) ^
               (size_t(quint32(c.y)) * 19349663u) ^
               (size_t(quint32(c.z)) * 83492791u);
    }
};

Cell cellOf(const QVector3D& p, double step) {
    auto index = [step](float value) {
        const double x = std::floor(value / step);
        if (!std::isfinite(x) || std::abs(x) > std::numeric_limits<int>::max() - 2.0)
            throw std::runtime_error("Invalid point coordinates or grid scale");
        return int(x);
    };
    return {index(p.x()), index(p.y()), index(p.z())};
}

template<class Visit>
void visitNeighbors(Cell c, Visit visit) {
    for (int z = -1; z <= 1; ++z)
        for (int y = -1; y <= 1; ++y)
            for (int x = -1; x <= 1; ++x)
                visit(Cell{c.x+x, c.y+y, c.z+z});
}

Eigen::Vector3d xyz(const QVector3D& p) { return {p.x(), p.y(), p.z()}; }

struct SupportPlane {
    Eigen::Vector3d normal;
    double offset;
};

std::optional<SupportPlane> detectSupport(const PointCloudGroupData& cloud, int direction, double tolerance) {
    // One representative per cell prevents dense samples from a small patch
    // from outweighing a widely observed support surface.
    std::unordered_map<Cell, bool, CellHash> cells;
    std::vector<Eigen::Vector3d> representatives;
    const double spacing = std::max(1.5, tolerance);
    for (const auto& p : cloud.points)
        if (cells.emplace(cellOf(p, spacing), true).second) representatives.push_back(xyz(p));
    std::vector<Eigen::Vector3d> samples;
    const size_t stride = std::max<size_t>(1, (representatives.size()+11999)/12000);
    for (size_t i = 0; i < representatives.size(); i += stride) samples.push_back(representatives[i]);
    if (samples.size() < 60) return std::nullopt;

    const int axis = direction / 2;
    const double sign = direction % 2 == 1 ? 1.0 : -1.0;
    std::vector<double> heights;
    heights.reserve(samples.size());
    for (const auto& p : samples) heights.push_back(sign*p[axis]);
    auto lower = heights.begin() + heights.size()*7/10;
    std::nth_element(heights.begin(), lower, heights.end());
    std::vector<Eigen::Vector3d> bottom;
    for (const auto& p : samples)
        if (sign*p[axis] >= *lower) bottom.push_back(p);

    std::mt19937 rng(41);
    std::uniform_int_distribution<size_t> randomIndex(0, bottom.size()-1);
    SupportPlane best{Eigen::Vector3d::Zero(), 0};
    size_t bestCount = 0;
    for (int iteration = 0; iteration < 750; ++iteration) {
        const auto& a = bottom[randomIndex(rng)];
        const auto& b = bottom[randomIndex(rng)];
        const auto& c = bottom[randomIndex(rng)];
        Eigen::Vector3d n = (b-a).cross(c-a);
        const double length = n.norm();
        if (length < 1e-6 || std::abs(n[axis]) < .90*length) continue;
        n *= (n[axis]*sign > 0 ? 1.0 : -1.0) / length;
        const double offset = n.dot(a);
        size_t count = 0;
        for (const auto& p : samples)
            if (std::abs(n.dot(p)-offset) <= tolerance) ++count;
        if (count > bestCount) {
            best = {n, offset};
            bestCount = count;
        }
    }
    if (bestCount < std::max<size_t>(30, samples.size()*6/100)) return std::nullopt;

    Eigen::Vector3d center = Eigen::Vector3d::Zero();
    std::vector<Eigen::Vector3d> support;
    for (const auto& p : samples) {
        if (std::abs(best.normal.dot(p)-best.offset) > tolerance) continue;
        support.push_back(p);
        center += p;
    }
    center /= double(support.size());
    Eigen::Matrix3d covariance = Eigen::Matrix3d::Zero();
    for (const auto& p : support) {
        const Eigen::Vector3d delta = p-center;
        covariance += delta*delta.transpose();
    }
    Eigen::SelfAdjointEigenSolver<Eigen::Matrix3d> fit(covariance/double(support.size()));
    if (fit.info() != Eigen::Success || fit.eigenvalues()[1] < 9.0) return std::nullopt;
    Eigen::Vector3d n = fit.eigenvectors().col(0);
    if (n[axis]*sign < 0) n = -n;
    if (n[axis]*sign < .90) return std::nullopt;
    return SupportPlane{n, n.dot(center)};
}

using CloudGrid = std::unordered_map<Cell, std::vector<qsizetype>, CellHash>;

std::vector<bool> referenceMatches(const PointCloudGroupData& cloud, const PointCloudGroupData& reference,
                                   double distance) {
    CloudGrid grid;
    for (qsizetype i = 0; i < reference.points.size(); ++i)
        grid[cellOf(reference.points[i], distance)].push_back(i);
    std::vector<bool> matches(size_t(cloud.points.size()), false);
    if (grid.empty()) return matches;
    const double squaredLimit = distance*distance;
    for (qsizetype i = 0; i < cloud.points.size(); ++i) {
        const auto& p = cloud.points[i];
        bool match = false;
        visitNeighbors(cellOf(p, distance), [&](const Cell& c) {
            if (match) return;
            const auto it = grid.find(c);
            if (it == grid.end()) return;
            for (const auto j : it->second) {
                if ((reference.points[j]-p).lengthSquared() <= squaredLimit) {
                    match = true;
                    return;
                }
            }
        });
        matches[size_t(i)] = match;
    }
    return matches;
}

struct OccupiedCell {
    Cell key;
    int component = -1;
};

std::vector<bool> foregroundComponent(const PointCloudGroupData& cloud, const std::vector<bool>& excluded,
                                      const CloudCleanupOptions& options) {
    std::unordered_map<Cell, int, CellHash> indices;
    std::vector<OccupiedCell> cells;
    std::vector<int> pointCells(size_t(cloud.points.size()), -1);
    for (qsizetype i = 0; i < cloud.points.size(); ++i) {
        if (excluded[size_t(i)]) continue;
        const auto& point = cloud.points[i];
        const auto key = cellOf(point, options.componentCellMM);
        const auto [it, added] = indices.emplace(key, int(cells.size()));
        if (added) cells.push_back({key});
        pointCells[size_t(i)] = it->second;
    }
    if (cells.empty()) throw std::runtime_error("No foreground after removal");
    std::vector<int> queue;
    int largest = -1;
    size_t largestSize = 0;
    for (int start = 0; start < int(cells.size()); ++start) {
        if (cells[size_t(start)].component >= 0) continue;
        queue.clear();
        queue.push_back(start);
        cells[size_t(start)].component = start;
        for (size_t i = 0; i < queue.size(); ++i) {
            visitNeighbors(cells[size_t(queue[i])].key, [&](const Cell& key) {
                const auto found = indices.find(key);
                if (found == indices.end()) return;
                auto& adjacent = cells[size_t(found->second)];
                if (adjacent.component >= 0) return;
                adjacent.component = start;
                queue.push_back(found->second);
            });
        }
        if (queue.size() > largestSize) {
            largest = start;
            largestSize = queue.size();
        }
    }
    std::vector<bool> keep(size_t(cloud.points.size()), false);
    for (size_t i = 0; i < keep.size(); ++i)
        keep[i] = pointCells[i] >= 0 && cells[size_t(pointCells[i])].component == largest;
    return keep;
}

bool supportsForeground(const PointCloudGroupData& cloud, const SupportPlane& plane,
                        const std::vector<bool>& keep, double tolerance, int axis) {
    Eigen::Vector3d supportMin = Eigen::Vector3d::Constant(std::numeric_limits<double>::infinity());
    Eigen::Vector3d supportMax = -supportMin;
    Eigen::Vector3d objectMin = supportMin, objectMax = supportMax;
    size_t count = 0;
    for (qsizetype i = 0; i < cloud.points.size(); ++i) {
        const auto p = xyz(cloud.points[i]);
        if (keep[size_t(i)]) {
            objectMin = objectMin.cwiseMin(p);
            objectMax = objectMax.cwiseMax(p);
            ++count;
        } else if (std::abs(plane.normal.dot(p)-plane.offset) <= tolerance) {
            supportMin = supportMin.cwiseMin(p);
            supportMax = supportMax.cwiseMax(p);
        }
    }
    if (count < 30) return false;
    const int u = (axis+1)%3, v = (axis+2)%3;
    const Eigen::Vector3d supportSpan = supportMax-supportMin;
    const Eigen::Vector3d objectSpan = objectMax-objectMin;
    const Eigen::Vector3d objectCenter = .5*(objectMin+objectMax);
    // Require a wider footprint underneath the selected object. A flat wall,
    // a single flat test piece, or a thin sliver is not enough evidence.
    return supportSpan[u] >= 12 && supportSpan[v] >= 12 &&
           supportSpan[u]*supportSpan[v] > 1.1*objectSpan[u]*objectSpan[v] &&
           objectCenter[u] >= supportMin[u] && objectCenter[u] <= supportMax[u] &&
           objectCenter[v] >= supportMin[v] && objectCenter[v] <= supportMax[v];
}
}

CloudCleanupResult cleanPointCloud(const PointCloudGroupData& cloud, const PointCloudGroupData& reference,
                                   const CloudCleanupOptions& options) {
    if (cloud.points.size() < 30 || cloud.points.size() > std::numeric_limits<int>::max() ||
        (cloud.hasColor && cloud.colors.size() != cloud.points.size()) ||
        options.bottomDirection < 0 || options.bottomDirection > 5 ||
        !std::isfinite(options.planeToleranceMM) || options.planeToleranceMM <= 0 ||
        !std::isfinite(options.referenceDistanceMM) || options.referenceDistanceMM <= 0 ||
        !std::isfinite(options.componentCellMM) || options.componentCellMM <= 0)
        throw std::runtime_error("Invalid cleanup input or options");

    CloudCleanupResult result;
    result.inputPoints = cloud.points.size();
    auto referenceMask = referenceMatches(cloud, reference, options.referenceDistanceMM);
    result.referenceRemoved = qsizetype(std::count(referenceMask.begin(), referenceMask.end(), true));
    if (!reference.points.isEmpty() && result.referenceRemoved < 30)
        throw std::runtime_error("Too little overlap with empty reference. Check the scan pose and coordinate frame.");

    std::vector<bool> keep;
    if (options.removeSupport) {
        const auto plane = detectSupport(cloud, options.bottomDirection, options.planeToleranceMM);
        if (plane) {
            auto excluded = referenceMask;
            qsizetype supportCount = 0;
            for (qsizetype i = 0; i < cloud.points.size(); ++i) {
                if (!excluded[size_t(i)] && plane->normal.dot(xyz(cloud.points[i])) >=
                        plane->offset-options.planeToleranceMM) {
                    excluded[size_t(i)] = true;
                    ++supportCount;
                }
            }
            if (supportCount > 0 && result.referenceRemoved+supportCount < cloud.points.size()-30) {
                auto candidate = foregroundComponent(cloud, excluded, options);
                if (supportsForeground(cloud, *plane, candidate, options.planeToleranceMM, options.bottomDirection/2)) {
                    keep = std::move(candidate);
                    result.supportRemoved = supportCount;
                }
            }
        }
    }
    if (keep.empty()) keep = foregroundComponent(cloud, referenceMask, options);
    const auto keptCount = qsizetype(std::count(keep.begin(), keep.end(), true));
    if (keptCount < 30) throw std::runtime_error("Too few connected foreground points");
    result.kept.name = QStringLiteral("清理后");
    result.kept.hasColor = cloud.hasColor;
    result.kept.points.reserve(keptCount);
    if (cloud.hasColor) result.kept.colors.reserve(keptCount);
    for (qsizetype i = 0; i < cloud.points.size(); ++i) {
        if (!keep[size_t(i)]) continue;
        result.kept.points.push_back(cloud.points[i]);
        if (cloud.hasColor) result.kept.colors.push_back(cloud.colors[i]);
    }
    result.disconnectedRemoved = result.inputPoints-keptCount-result.referenceRemoved-result.supportRemoved;
    return result;
}

namespace {
void writePointCloud(QFileDevice& file, const PointCloudGroupData& cloud) {
    if (cloud.points.isEmpty() || (cloud.hasColor && cloud.colors.size() != cloud.points.size()))
        throw std::runtime_error("Empty or invalid point cloud");
    auto write = [&file](const QByteArray& data) {
        if (file.write(data) != data.size()) throw std::runtime_error(file.errorString().toStdString());
    };
    QByteArray header = "ply\nformat binary_little_endian 1.0\ncomment units millimetres\nelement vertex ";
    header += QByteArray::number(cloud.points.size());
    header += "\nproperty float x\nproperty float y\nproperty float z\n";
    if (cloud.hasColor) header += "property uchar red\nproperty uchar green\nproperty uchar blue\n";
    write(header+"end_header\n");
    const qsizetype stride = cloud.hasColor ? 15 : 12;
    constexpr qsizetype batch = 8192;
    QByteArray data;
    for (qsizetype first = 0; first < cloud.points.size(); first += batch) {
        const qsizetype count = std::min(batch, cloud.points.size()-first);
        data.resize(count*stride);
        char* bytes = data.data();
        for (qsizetype i = 0; i < count; ++i, bytes += stride) {
            const auto& point = cloud.points[first+i];
            for (int axis = 0; axis < 3; ++axis) {
                const float value = point[axis];
                quint32 bits;
                std::memcpy(&bits, &value, sizeof(bits));
                qToLittleEndian(bits, bytes+4*axis);
            }
            if (cloud.hasColor) {
                const auto color = cloud.colors[first+i];
                bytes[12] = char(qRed(color));
                bytes[13] = char(qGreen(color));
                bytes[14] = char(qBlue(color));
            }
        }
        write(data);
    }
}
}

void saveCleanedPointCloud(const QString& path, const PointCloudGroupData& cloud) {
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) throw std::runtime_error(file.errorString().toStdString());
    writePointCloud(file, cloud);
    if (!file.commit()) throw std::runtime_error(file.errorString().toStdString());
}

void saveEditedPointCloud(const QString& path, const PointCloudGroupData& cloud) {
    QTemporaryFile file(QFileInfo(path).absolutePath() + QStringLiteral("/.point-cloud-XXXXXX"));
    if (!file.open()) throw std::runtime_error(file.errorString().toStdString());
    writePointCloud(file, cloud);
    if (!file.flush() || !file.rename(path)) throw std::runtime_error(file.errorString().toStdString());
    file.setAutoRemove(false);
}
