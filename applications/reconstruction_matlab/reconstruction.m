%% reconstruction.m
% 使用逐像素深度-相位映射，将一组实物绝对相位重建为点云。
% 默认输出为原始相机光轴深度cameraZ：近处小、远处大。

clc;
totalTimer = tic;

%% ==================== 1. 路径和参数 ====================
scriptDir = fileparts(mfilename('fullpath'));
phaseFile = fullfile(scriptDir, 'onegroup_depth_result', 'phase_results.mat');
calibrationFile = fullfile(scriptDir, 'depth_results', 'depth_calibration.mat');
outputDir = fullfile(scriptDir, 'reconstruction_results');

blockRows = 256;                % 分块行数；越大越快但占用更多内存
minDepthMM = 200;               % 有效深度下限(mm)
maxDepthMM = 500;               % 有效深度上限(mm)
depthMode = 'camera_z';         % 深度轴：camera_z 或 near_to_far
writePLY = true;                % 是否输出PLY点云文件
writeDepthPNG = true;           % 是否输出深度预览PNG
showPreview = false;            % 是否显示三维预览窗口
previewPointCount = 150000;     % 预览最多显示的点数，不影响实际输出

% ===== 深度图/轮廓后处理参数 =====
enableDepthPostprocess = false;      % true=启用，false=保持原始深度结果
depthMaskErosionRadius = 2;          % 有效掩膜向内收缩的像素半径；去掉轮廓混合像素,0=不收缩；增大可使边缘更干净但会损失轮廓
enableDepthMedianFilter = false;     % 是否做中值滤波；适合去除孤立深度毛刺
depthMedianKernel = 3;               % 中值窗口
enableDepthBilateralFilter = true;  % 双边滤波:平滑表面同时尽量保留边缘
bilateralDegreeOfSmoothingMM = 2;    % 双边滤波的深度平滑强度(mm)；越大越平滑
bilateralSpatialSigma = 2;           % 双边滤波空间范围(像素)；越大影响邻域越大
enableDepthGradientFilter = false;   % 是否删除深度突变点；可去除前景/背景混合点
depthGradientThresholdMM = 15;       % 深度梯度阈值(mm)；越小越容易删除轮廓附近点

% Point-cloud post-processing. The raw reconstructed points are kept in the
% MAT file and an optional raw PLY is written for before/after comparison.
% ===== 点云后处理参数 =====
enablePointCloudPostprocess = true; % 是否执行点云阶段的后处理
writeRawPLY = false;                 % 是否额外保存未处理的原始PLY，便于对比
postprocessVoxelSizeMM = 0.2;        % 体素尺寸(mm)；0=不降采样，增大可减少点数和散乱
enableStatisticalFilter = true;      % 是否删除孤立离群点
statisticalNumNeighbors = 24;        % 每个点用于判断邻域密度的邻居数
statisticalStdMultiplier = 1.5;      % 离群阈值；越小越严格，可能误删边缘点

assert(isfile(phaseFile), '找不到绝对相位文件：%s', phaseFile);
assert(isfile(calibrationFile), '找不到深度标定文件：%s', calibrationFile);
if ~exist(outputDir, 'dir'), mkdir(outputDir); end

%% ==================== 2. 读取相位和标定结果 ====================
phaseData = load(phaseFile, 'result');
assert(isfield(phaseData, 'result'), 'phase_results.mat中缺少result变量。');
phaseResult = phaseData.result;
absolutePhase = single(phaseResult.absolutePhase);
phaseValid = logical(phaseResult.validMask) & isfinite(absolutePhase);
clear phaseData phaseResult;

% 一次性载入映射数组，避免每个分块都触发一次MAT文件切片读取。
% 这些数组通常只占几百MB，远小于重建过程中反复读盘的时间成本。
calibrationData = load(calibrationFile, 'info', 'cameraParams', ...
    'coeffs_map', 'phase_center', 'phase_scale', 'valid_mask');
assert(isfield(calibrationData, 'info') && calibrationData.info.completed, ...
    '深度标定文件尚未完成。');
cameraParams = calibrationData.cameraParams;
calibration = calibrationData;
clear calibrationData;

[H, W] = size(absolutePhase);
imageSize = double(cameraParams.ImageSize);
assert(isequal([H, W], imageSize), ...
    '相位图尺寸[%d %d]与相机标定尺寸[%d %d]不一致。', ...
    H, W, imageSize(1), imageSize(2));

mapValid = calibration.valid_mask;
assert(isequal(size(mapValid), [H, W]), ...
    '深度映射有效掩膜与相位图尺寸不一致。');

validMask = phaseValid & mapValid;
fprintf('相位有效像素：%d\n', nnz(phaseValid));
fprintf('深度映射有效像素：%d\n', nnz(mapValid));
fprintf('初始重叠像素：%d（%.2f%%）\n', nnz(validMask), ...
    100 * nnz(validMask) / numel(validMask));

pointCapacity = nnz(validMask);
points = zeros(pointCapacity, 3, 'single');
depthMap = nan(H, W, 'single');
cameraDepthMap = nan(H, W, 'single');
reconstructionValid = false(H, W);
pointCount = 0;

assert(ismember(depthMode, {'near_to_far', 'camera_z'}), ...
    'depthMode必须为near_to_far或camera_z。');
if strcmp(depthMode, 'near_to_far')
    % 采用当前筛选范围的对称参考面，使反向后仍可使用同一范围筛选。
    depthReferenceMM = minDepthMM + maxDepthMM;
else
    depthReferenceMM = NaN;
end

% 只在最终可能有效的外接框内计算相机光线。
[validRows] = find(any(validMask, 2));
[validCols] = find(any(validMask, 1));
assert(~isempty(validRows) && ~isempty(validCols), ...
    '相位和深度映射没有重叠的有效像素。');
rowMin = validRows(1);
rowMax = validRows(end);
colMin = validCols(1);
colMax = validCols(end);
fprintf('有效区域外接框：rows %d:%d, cols %d:%d\n', ...
    rowMin, rowMax, colMin, colMax);
[rayX, rayY] = precompute_normalized_rays(rowMin:rowMax, colMin:colMax, cameraParams);
clear validRows validCols;

%% ==================== 3. 分块求深度和三维坐标 ====================
for rowStart = rowMin:blockRows:rowMax
    rowEnd = min(rowStart + blockRows - 1, rowMax);
    rows = rowStart:rowEnd;
    h = numel(rows);

    localRows = (rowStart - rowMin + 1):(rowEnd - rowMin + 1);
    phaseBlock = absolutePhase(rowStart:rowEnd, colMin:colMax);
    validBlock = validMask(rowStart:rowEnd, colMin:colMax);

    % 系数按polyval要求降幂排列：[二次项，一次项，常数项]。
    coeff = calibration.coeffs_map(rowStart:rowEnd, colMin:colMax, :);
    center = calibration.phase_center(rowStart:rowEnd, colMin:colMax);
    scale = calibration.phase_scale(rowStart:rowEnd, colMin:colMax);

    scaleSafe = scale;
    scaleSafe(~isfinite(scaleSafe) | abs(scaleSafe) < eps('single')) = 1;
    s = (phaseBlock - center) ./ scaleSafe;
    cameraZ = (coeff(:, :, 1) .* s + coeff(:, :, 2)) .* s + coeff(:, :, 3);
    if strcmp(depthMode, 'near_to_far')
        z = depthReferenceMM - cameraZ;
    else
        z = cameraZ;
    end

    validBlock = validBlock & isfinite(z) & ...
        z >= minDepthMM & z <= maxDepthMM;

    zVector = z(:);
    keep = validBlock(:);
    nKeep = nnz(keep);
    if nKeep > 0
        idx = pointCount + (1:nKeep);
        rayXBlock = rayX(localRows, :);
        rayYBlock = rayY(localRows, :);
        cameraZVector = cameraZ(:);
        points(idx, 1) = cameraZVector(keep) .* rayXBlock(keep);
        points(idx, 2) = cameraZVector(keep) .* rayYBlock(keep);
        points(idx, 3) = single(zVector(keep));
        pointCount = pointCount + nKeep;
        zDisplay = z;
        zDisplay(~validBlock) = NaN;
        depthMap(rowStart:rowEnd, colMin:colMax) = single(zDisplay);
        cameraZDisplay = cameraZ;
        cameraZDisplay(~validBlock) = NaN;
        cameraDepthMap(rowStart:rowEnd, colMin:colMax) = single(cameraZDisplay);
        reconstructionValid(rowStart:rowEnd, colMin:colMax) = validBlock;
        clear zDisplay cameraZDisplay cameraZVector;
    end

    if mod(rowEnd - rowMin + 1, blockRows * 10) == 0 || rowEnd == rowMax
        fprintf('重建进度：%d/%d有效区域行\n', rowEnd - rowMin + 1, rowMax - rowMin + 1);
    end

    clear phaseBlock validBlock coeff center scale scaleSafe s z cameraZ;
    clear zVector keep rayXBlock rayYBlock localRows cameraZVector;
end

points = points(1:pointCount, :);
fprintf('深度与坐标计算耗时：%.2f s\n', toc(totalTimer));

if enableDepthPostprocess
    depthOptions = struct( ...
        'maskErosionRadius', depthMaskErosionRadius, ...
        'medianFilter', enableDepthMedianFilter, ...
        'medianKernel', depthMedianKernel, ...
        'bilateralFilter', enableDepthBilateralFilter, ...
        'bilateralDegreeOfSmoothingMM', bilateralDegreeOfSmoothingMM, ...
        'bilateralSpatialSigma', bilateralSpatialSigma, ...
        'gradientFilter', enableDepthGradientFilter, ...
        'gradientThresholdMM', depthGradientThresholdMM);
    [cameraDepthMap, reconstructionValid, depthPostprocessInfo] = ...
        postprocess_depth_maps(cameraDepthMap, reconstructionValid, depthOptions);
    if strcmp(depthMode, 'near_to_far')
        depthMap = single(depthReferenceMM - cameraDepthMap);
    else
        depthMap = single(cameraDepthMap);
    end
    depthMap(~reconstructionValid) = NaN;

    % Rebuild XYZ so the filtered depth map and output point cloud agree.
    [filteredRows, filteredCols] = find(reconstructionValid);
    localRowsFiltered = filteredRows - rowMin + 1;
    localColsFiltered = filteredCols - colMin + 1;
    rayIndices = sub2ind(size(rayX), localRowsFiltered, localColsFiltered);
    cameraZValues = cameraDepthMap(reconstructionValid);
    outputDepthValues = depthMap(reconstructionValid);
    points = [cameraZValues .* rayX(rayIndices), ...
        cameraZValues .* rayY(rayIndices), outputDepthValues];
    pointCount = size(points, 1);
else
    depthPostprocessInfo = struct('enabled', false);
end

% Keep the pixel-domain reconstruction unchanged, but post-process the 3-D
% points before writing the point-cloud outputs.
rawPoints = points;
rawPointCount = size(rawPoints, 1);
postprocessOptions = struct( ...
    'enable', enablePointCloudPostprocess, ...
    'voxelSizeMM', postprocessVoxelSizeMM, ...
    'statisticalFilter', enableStatisticalFilter, ...
    'numNeighbors', statisticalNumNeighbors, ...
    'stdMultiplier', statisticalStdMultiplier);
[points, postprocessInfo] = postprocess_point_cloud(rawPoints, postprocessOptions);
pointCount = size(points, 1);
fprintf('点云后处理：%d -> %d 点（%.2f%%保留）\n', rawPointCount, ...
    pointCount, 100 * pointCount / max(1, rawPointCount));

%% ==================== 4. 保存结果 ====================
reconstructionInfo = struct();
reconstructionInfo.phaseFile = phaseFile;
reconstructionInfo.calibrationFile = calibrationFile;
if strcmp(depthMode, 'near_to_far')
    reconstructionInfo.coordinateSystem = 'camera XY + near-to-far reflected depth axis';
    reconstructionInfo.depthDefinition = 'near-to-far output depth = depthReferenceMM - camera optical-axis Z';
else
    reconstructionInfo.coordinateSystem = 'camera';
    reconstructionInfo.depthDefinition = 'camera optical-axis Z; near points have smaller values';
end
reconstructionInfo.cameraDepthDefinition = 'original camera optical-axis Z';
reconstructionInfo.unit = 'mm';
reconstructionInfo.pointCount = pointCount;
reconstructionInfo.rawPointCount = rawPointCount;
reconstructionInfo.validPixelRatio = nnz(reconstructionValid) / numel(reconstructionValid);
reconstructionInfo.minDepthMM = minDepthMM;
reconstructionInfo.maxDepthMM = maxDepthMM;
reconstructionInfo.depthMode = depthMode;
reconstructionInfo.depthReferenceMM = depthReferenceMM;
reconstructionInfo.pointCloudPostprocess = postprocessInfo;
reconstructionInfo.depthMapPostprocess = depthPostprocessInfo;

matOutput = fullfile(outputDir, 'reconstruction_result.mat');
save(matOutput, 'points', 'rawPoints', 'depthMap', 'cameraDepthMap', 'reconstructionValid', ...
    'reconstructionInfo', 'cameraParams', '-v7.3');

if writePLY
    plyOutput = fullfile(outputDir, 'reconstruction_pointcloud.ply');
    write_binary_ply(plyOutput, points);
    if writeRawPLY
        rawPlyOutput = fullfile(outputDir, 'reconstruction_pointcloud_raw.ply');
        write_binary_ply(rawPlyOutput, rawPoints);
    end
end

if writeDepthPNG
    depthOutput = fullfile(outputDir, 'depth_map.png');
    depthForDisplay = depthMap;
    depthForDisplay(~reconstructionValid) = NaN;
    fig = figure('Visible', 'off', 'Color', 'w');
    imagesc(depthForDisplay);
    axis image;
    colorbar;
    title('重建深度图 / mm');
    exportgraphics(fig, depthOutput, 'Resolution', 150);
    close(fig);
end

if showPreview && pointCount > 0
    step = max(1, ceil(pointCount / previewPointCount));
    sample = 1:step:pointCount;
    figure('Name', '三维重建预览', 'Color', 'w');
    scatter3(points(sample, 1), points(sample, 2), points(sample, 3), ...
        1, points(sample, 3), '.');
    axis equal;
    xlabel('X / mm'); ylabel('Y / mm'); zlabel('Z / mm');
    title(sprintf('点云预览：%d / %d 点', numel(sample), pointCount));
    colorbar;
    view(3);
    grid on;
end

fprintf('\n重建完成。\n');
fprintf('有效三维点：%d\n', pointCount);
fprintf('有效像素比例：%.2f%%\n', ...
    100 * reconstructionInfo.validPixelRatio);
fprintf('总耗时：%.2f s\n', toc(totalTimer));
fprintf('MAT结果：%s\n', matOutput);
if writePLY, fprintf('PLY点云：%s\n', plyOutput); end
if writePLY && writeRawPLY, fprintf('原始PLY点云：%s\n', rawPlyOutput); end

%% ==================== 函数：预计算归一化相机光线 ====================
function [rayX, rayY] = precompute_normalized_rays(rows, cols, cameraParams)
    % 直接反解Brown-Conrady畸变，输出K^-1*[u;v;1]的前两项。
    K = single(cameraParams.IntrinsicMatrix');
    radial = single(cameraParams.RadialDistortion(:)');
    tangential = single(cameraParams.TangentialDistortion(:)');
    radial(end+1:3) = 0;
    tangential(end+1:2) = 0;

    fx = K(1, 1);
    fy = K(2, 2);
    skew = K(1, 2);
    cx = K(1, 3);
    cy = K(2, 3);

    [u, v] = meshgrid(single(cols), single(rows));
    yd = (v - cy) / fy;
    xd = (u - cx - skew * yd) / fx;
    x = xd;
    y = yd;

    for iter = 1:8
        r2 = x .* x + y .* y;
        r4 = r2 .* r2;
        radialScale = 1 + radial(1) * r2 + radial(2) * r4 + ...
            radial(3) * r4 .* r2;
        deltaX = 2 * tangential(1) .* x .* y + ...
            tangential(2) .* (r2 + 2 * x .* x);
        deltaY = tangential(1) .* (r2 + 2 * y .* y) + ...
            2 * tangential(2) .* x .* y;
        x = (xd - deltaX) ./ radialScale;
        y = (yd - deltaY) ./ radialScale;
    end

    rayX = single(x);
    rayY = single(y);
end

%% ==================== 函数：二进制PLY写出 ====================
function write_binary_ply(filename, points)
    fid = fopen(filename, 'w', 'ieee-le');
    assert(fid >= 0, '无法创建PLY文件：%s', filename);
    cleanup = onCleanup(@() fclose(fid)); %#ok<NASGU>

    fprintf(fid, 'ply\n');
    fprintf(fid, 'format binary_little_endian 1.0\n');
    fprintf(fid, 'element vertex %d\n', size(points, 1));
    fprintf(fid, 'property float x\n');
    fprintf(fid, 'property float y\n');
    fprintf(fid, 'property float z\n');
    fprintf(fid, 'end_header\n');
    fwrite(fid, single(points.'), 'single');
end

%% ==================== 函数：深度图边缘后处理 ====================
function [depth, valid, info] = postprocess_depth_maps(depth, valid, options)
depth = single(depth);
valid = logical(valid) & isfinite(depth);
info = struct('enabled', true, 'inputPixelCount', nnz(valid), ...
    'removedByErosion', 0, 'medianFilter', options.medianFilter, ...
    'bilateralFilter', options.bilateralFilter, ...
    'removedByGradient', 0, 'outputPixelCount', 0);

if options.maskErosionRadius > 0
    before = nnz(valid);
    valid = imerode(valid, strel('disk', options.maskErosionRadius));
    info.removedByErosion = before - nnz(valid);
end
if ~any(valid(:))
    depth(:) = NaN;
    info.outputPixelCount = 0;
    return;
end

% Filtering functions do not handle NaN reliably. Fill only temporarily;
% invalid pixels are restored after filtering and never become 3-D points.
fillValue = median(depth(valid));
work = depth;
work(~valid) = fillValue;

if options.medianFilter
    k = options.medianKernel;
    assert(mod(k, 2) == 1 && k >= 3, 'depthMedianKernel必须为大于等于3的奇数。');
    work = medfilt2(work, [k k], 'symmetric');
end
if options.bilateralFilter
    assert(exist('imbilatfilt', 'file') == 2, ...
        '启用双边滤波需要 Image Processing Toolbox 的 imbilatfilt。');
    work = imbilatfilt(work, options.bilateralDegreeOfSmoothingMM, ...
        options.bilateralSpatialSigma);
end

if options.gradientFilter
    [gx, gy] = gradient(work);
    edgePixels = hypot(gx, gy) > options.gradientThresholdMM;
    before = nnz(valid);
    valid(edgePixels) = false;
    info.removedByGradient = before - nnz(valid);
end

depth = single(work);
depth(~valid) = NaN;
info.outputPixelCount = nnz(valid);
end

%% ==================== 函数：点云后处理 ====================
function [filteredPoints, info] = postprocess_point_cloud(points, options)
    filteredPoints = single(points);
    info = struct();
    info.enabled = logical(options.enable);
    info.inputPointCount = size(filteredPoints, 1);
    info.voxelSizeMM = options.voxelSizeMM;
    info.statisticalFilter = logical(options.statisticalFilter);
    info.numNeighbors = options.numNeighbors;
    info.stdMultiplier = options.stdMultiplier;
    info.voxelPointCount = info.inputPointCount;
    info.removedByStatisticalFilter = 0;
    info.outputPointCount = info.inputPointCount;

    if ~info.enabled || isempty(filteredPoints)
        return;
    end
    assert(size(filteredPoints, 2) == 3, ...
        '点云必须是 N x 3 的 XYZ 数组。');
    assert(all(isfinite(filteredPoints), 'all'), ...
        '点云包含 NaN 或 Inf，不能进行后处理。');

    % Voxel averaging reduces the cost of neighbor-based filtering and makes
    % the output density independent of the camera pixel sampling density.
    if options.voxelSizeMM > 0
        assert(exist('pointCloud', 'file') == 2 && ...
               exist('pcdownsample', 'file') == 2, ...
               '需要 Computer Vision Toolbox 的 pointCloud/pcdownsample。');
        cloud = pointCloud(filteredPoints);
        cloud = pcdownsample(cloud, 'gridAverage', options.voxelSizeMM);
        filteredPoints = single(cloud.Location);
    end
    info.voxelPointCount = size(filteredPoints, 1);

    if options.statisticalFilter && ...
            size(filteredPoints, 1) > max(3, options.numNeighbors)
        assert(exist('pcdenoise', 'file') == 2, ...
            '需要 Computer Vision Toolbox 的 pcdenoise。');
        cloud = pointCloud(filteredPoints);
        [cloud, inlierIndices] = pcdenoise(cloud, ...
            'NumNeighbors', options.numNeighbors, ...
            'Threshold', options.stdMultiplier);
        filteredPoints = single(cloud.Location);
        info.removedByStatisticalFilter = info.voxelPointCount - ...
            numel(inlierIndices);
    end

    info.outputPointCount = size(filteredPoints, 1);
end
