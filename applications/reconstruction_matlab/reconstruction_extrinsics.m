%% reconstruction_extrinsics.m
% 使用逐像素深度-相位映射，将一组实物绝对相位重建为点云。
% 点云默认转换到平台坐标系；深度筛选和depthMap仍使用cameraZ定义。

clc;
totalTimer = tic;

%% ==================== 1. 路径和参数 ====================
scriptDir = fileparts(mfilename('fullpath'));
phaseFile = fullfile(scriptDir, 'onegroup_depth_result', 'phase_results.mat');
calibrationFile = fullfile(scriptDir, 'depth_results', 'depth_calibration.mat');
platformExtrinsicsFile = fullfile(scriptDir, 'platform_extrinsics.mat');
outputDir = fullfile(scriptDir, 'reconstruction_results');

blockRows = 256;                % 较大分块可明显减少matfile访问次数
minDepthMM = 300;               % 当前depthMode下的深度下限
maxDepthMM = 400;               % 当前depthMode下的深度上限
depthMode = 'camera_z';         % 默认使用camera_z；可选near_to_far
writePLY = true;
writeDepthPNG = true;
showPreview = false;
previewPointCount = 150000;
usePlatformCoordinates = true; % 将输出点云从相机坐标转换到平台坐标

assert(isfile(phaseFile), '找不到绝对相位文件：%s', phaseFile);
assert(isfile(calibrationFile), '找不到深度标定文件：%s', calibrationFile);
if usePlatformCoordinates
    assert(isfile(platformExtrinsicsFile), ...
        '找不到平台外参文件：%s', platformExtrinsicsFile);
end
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

if usePlatformCoordinates
    extrinsicsData = load(platformExtrinsicsFile, ...
        'R_camera_to_platform', 't_camera_to_platform');
    assert(isfield(extrinsicsData, 'R_camera_to_platform') && ...
        isfield(extrinsicsData, 't_camera_to_platform'), ...
        '平台外参文件缺少相机到平台的旋转矩阵或平移向量。');
    R_camera_to_platform = single(extrinsicsData.R_camera_to_platform);
    t_camera_to_platform = single(extrinsicsData.t_camera_to_platform(:).');
    assert(isequal(size(R_camera_to_platform), [3, 3]) && ...
        numel(t_camera_to_platform) == 3 && ...
        all(isfinite(R_camera_to_platform(:))) && ...
        all(isfinite(t_camera_to_platform)), ...
        '平台外参文件中的相机到平台变换无效。');
    clear extrinsicsData;
end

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
cameraPoints = zeros(pointCapacity, 3, 'single');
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
        cameraPoints(idx, 1) = cameraZVector(keep) .* rayXBlock(keep);
        cameraPoints(idx, 2) = cameraZVector(keep) .* rayYBlock(keep);
        cameraPoints(idx, 3) = cameraZVector(keep);
        points(idx, 1) = cameraPoints(idx, 1);
        points(idx, 2) = cameraPoints(idx, 2);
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
cameraPoints = cameraPoints(1:pointCount, :);

if usePlatformCoordinates
    % 行向量约定：P_platform = P_camera * R_camera_to_platform + t_camera_to_platform。
    points = bsxfun(@plus, ...
        cameraPoints * R_camera_to_platform, t_camera_to_platform);
    fprintf('已将 %d 个点从相机坐标系转换到平台坐标系。\n', pointCount);
end
fprintf('深度与坐标计算耗时：%.2f s\n', toc(totalTimer));

%% ==================== 4. 保存结果 ====================
reconstructionInfo = struct();
reconstructionInfo.phaseFile = phaseFile;
reconstructionInfo.calibrationFile = calibrationFile;
reconstructionInfo.platformExtrinsicsFile = platformExtrinsicsFile;
reconstructionInfo.platformCoordinates = usePlatformCoordinates;
if usePlatformCoordinates
    reconstructionInfo.coordinateSystem = ...
        'platform; origin=checkerboard center, Z=0=checkerboard plane';
else
    if strcmp(depthMode, 'near_to_far')
        reconstructionInfo.coordinateSystem = 'camera XY + near-to-far reflected depth axis';
    else
        reconstructionInfo.coordinateSystem = 'camera';
    end
end
if strcmp(depthMode, 'near_to_far')
    reconstructionInfo.depthDefinition = ...
        'near-to-far output depth = depthReferenceMM - camera optical-axis Z';
else
    reconstructionInfo.depthDefinition = ...
        'camera optical-axis Z; near points have smaller values';
end
reconstructionInfo.cameraDepthDefinition = 'original camera optical-axis Z';
if usePlatformCoordinates
    reconstructionInfo.pointCoordinateDefinition = ...
        'points is in platform coordinates; cameraPoints stores original camera coordinates';
else
    reconstructionInfo.pointCoordinateDefinition = ...
        'points and cameraPoints are in camera coordinates';
end
reconstructionInfo.unit = 'mm';
reconstructionInfo.pointCount = pointCount;
reconstructionInfo.validPixelRatio = nnz(reconstructionValid) / numel(reconstructionValid);
reconstructionInfo.minDepthMM = minDepthMM;
reconstructionInfo.maxDepthMM = maxDepthMM;
reconstructionInfo.depthMode = depthMode;
reconstructionInfo.depthReferenceMM = depthReferenceMM;

matOutput = fullfile(outputDir, 'reconstruction_result.mat');
save(matOutput, 'points', 'cameraPoints', 'depthMap', 'cameraDepthMap', 'reconstructionValid', ...
    'reconstructionInfo', 'cameraParams', '-v7.3');

if writePLY
    plyOutput = fullfile(outputDir, 'reconstruction_pointcloud.ply');
    write_binary_ply(plyOutput, points);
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
    if usePlatformCoordinates
        xlabel('平台 X / mm'); ylabel('平台 Y / mm'); zlabel('平台 Z / mm');
        previewTitle = '平台坐标系点云预览';
    else
        xlabel('相机 X / mm'); ylabel('相机 Y / mm'); zlabel('相机 Z / mm');
        previewTitle = '相机坐标系点云预览';
    end
    title(sprintf('%s：%d / %d 点', previewTitle, numel(sample), pointCount));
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
