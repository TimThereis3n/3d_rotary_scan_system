%% reconstruction_ICP.m
% Rotary structured-light reconstruction in one self-contained script.
% Each group is decoded, reconstructed, angle-seeded, ICP-registered,
% and merged. No AprilTag or physical marker files are required.

clc;
clear;
totalTimer = tic;

%% ==================== Parameters ====================
scriptDir = fileparts(mfilename('fullpath'));

% @parameter inputRoot: rotary_scan directory containing group_* folders.
% inputRoot = fullfile(scriptDir, '..', 'image_saved', 'rotary_scan');
inputRoot = fullfile(scriptDir, '..', 'image_saved', 'rotary_objects','david');
% @parameter calibrationFile: pixel-wise depth-phase calibration result.
calibrationFile = fullfile(scriptDir, 'depth_results', 'depth_calibration.mat');
% @parameter cameraFile: camera intrinsic and distortion calibration.
cameraFile = fullfile(scriptDir, 'cameraParams.mat');
% @parameter outputDir: output MAT, PLY and registration diagnostics.
outputDir = fullfile(scriptDir, 'reconstruction_results', 'rotary_icp');

% @parameter saveGroupMaps: save absolute-phase and depth PNGs for every group.
saveGroupMaps = false;
% @parameter saveGroupPointClouds: save each postprocessed local point cloud as PLY.
saveGroupPointClouds = false;

% @parameter minDepthMM/maxDepthMM: accepted camera optical-axis depth range.
minDepthMM = 300;
maxDepthMM = 500;
% @parameter depthMode: camera_z keeps calibrated camera Z; near_to_far reverses it.
depthMode = 'camera_z';
% @parameter blockRows: reconstruction block height.
blockRows = 128;

% @parameter phase decoding thresholds.
minModulation = 10;             % Reject weak fringe response in projector shadows.
minContrast = 20;
grayConfidence = 0.05;
recoverGrayBoundary = true;    % restore ambiguous Gray-code pixels.
recoveryPhaseGuard = 0.05;
removeSaturated = true;
saturationValue = 245;

% 无标记点配准：只使用旋转台的粗略步进作为 ICP 初值。
% 该角度不是反馈值，只用于在候选角度中搜索；实际角度由 ICP 选择。
nominalStepDeg = 18.0;
angleSearchHalfRangeDeg = 10.0;  % 保留±10°搜索范围
angleSearchStepDeg = 2.0;        % 粗搜索，减少ICP次数
% 按旋转台机械结构，轴线从相机坐标看为 Y 轴。
rotationAxis = [0, 1, 0];       % 自动选择关闭时使用的轴
autoSelectRotationAxis = false; % 自由ICP初值比较不能标定机械转轴，默认关闭
rotationDirection = -1;         % 旋转方向：+1 或 -1；固定方向可避免ICP选错镜像解
anglePriorWeight = 0.20;        % 角度先验惩罚(mm/deg)，越大越信任nominalStepDeg
maxRegistrationRMSE = 5.0;      % ICP误差上限(mm)，超过则保存诊断并停止，不强行合并
maxReferenceGroupGap = 4;       % 当前组最多尝试前面4组，绕开遮挡严重的相邻组
reuseLocalCache = true;        % 复用局部点云；原图/标定/重建参数变化时自动失效
quality = struct('maxTranslationMM', 2000, ...      % 相对变换平移上限，兼容相机原点外的旋转中心
    'distanceMM', 5, ...                      % 判断真实重叠的最近邻距离(mm)
    'minOverlap', 0.30, ...                   % 两个方向均至少30%的点在距离阈值内
    'maxRMSE', 5, ...                         % 双向截尾欧氏距离RMSE上限(mm)
    'maxGlobalCoordinateMM', 5000);           % 全局坐标绝对值上限，阻止误差传播

% ===== 与单视角 reconstruction.m 一致的后处理参数 =====
enableDepthPostprocess = true;       % 是否启用深度图后处理
depthMaskErosionRadius = 1;          % 有效掩膜向内收缩像素数，0=关闭
enableDepthOutlierFilter = true;    % Reject local depth outliers without smoothing.
depthOutlierThresholdMM = 3;        % Minimum deviation from neighboring median.
depthOutlierMADMultiplier = 4;      % Relax threshold on locally varying surfaces.
depthOutlierMinNeighbors = 4;       % Required valid neighbors in a 3x3 window.
enableDepthMedianFilter = false;     % 是否使用中值滤波去除深度毛刺
depthMedianKernel = 3;               % 中值窗口，必须为奇数
enableDepthBilateralFilter = false;  % 是否使用双边滤波保留轮廓
bilateralDegreeOfSmoothingMM = 2;    % 双边滤波深度平滑强度(mm)
bilateralSpatialSigma = 2;           % 双边滤波空间范围(像素)
enableDepthGradientFilter = false;   % 是否剔除深度突变点
depthGradientThresholdMM = 15;       % 深度梯度阈值(mm)

enablePointCloudPostprocess = true;  % 是否启用点云后处理
writeRawPLY = false;                 % 是否保存合并前的原始PLY
postprocessVoxelSizeMM = 0.2;        % 点云体素尺寸(mm)，0=关闭
enableStatisticalFilter = true;      % 是否删除统计离群点
statisticalNumNeighbors = 24;        % 统计滤波邻居数
statisticalStdMultiplier = 1.5;      % 统计滤波阈值，越小越严格

% @parameter localVoxelSizeMM: voxel size used only for ICP registration.
localVoxelSizeMM = 1.0;
% @parameter outputVoxelSizeMM: final merge voxel size; zero disables it.
% 步长相对于点云范围决定网格大小；必须先拒绝发散坐标。
outputVoxelSizeMM = 0.2;
% @parameter ICP controls.
icpMaxIterations = 40;           % 快速配准；失败时再扩大范围/迭代次数
icpInlierRatio = 0.35;           % 只用约35%%最可靠对应点，避免非重叠区域拉坏配准
icpMetric = 'pointToPoint';       % 转轴约束最小二乘使用点到点残差
showPreview = true;
previewPointCount = 180000;

assert(isfolder(inputRoot), 'Input directory not found: %s', inputRoot);
assert(isfile(calibrationFile), 'Calibration file not found: %s', calibrationFile);
assert(isfile(cameraFile), 'Camera file not found: %s', cameraFile);
assert(ismember(depthMode, {'camera_z', 'near_to_far'}), ...
    'depthMode must be camera_z or near_to_far.');
if ~exist(outputDir, 'dir'), mkdir(outputDir); end
groupMapOutputDir = fullfile(outputDir, 'group_maps');
if saveGroupMaps && ~exist(groupMapOutputDir, 'dir'), mkdir(groupMapOutputDir); end
groupPointCloudDir = fullfile(outputDir, 'group_pointclouds');
if saveGroupPointClouds && ~exist(groupPointCloudDir, 'dir'), mkdir(groupPointCloudDir); end
cacheDir = fullfile(outputDir, 'local_cache');
if ~isfolder(cacheDir), mkdir(cacheDir); end
cacheOptions = {minDepthMM,maxDepthMM,depthMode,minModulation,minContrast, ...
    grayConfidence,recoverGrayBoundary,recoveryPhaseGuard,removeSaturated,saturationValue, ...
    enableDepthPostprocess,depthMaskErosionRadius,enableDepthMedianFilter,depthMedianKernel, ...
    enableDepthBilateralFilter,bilateralDegreeOfSmoothingMM,bilateralSpatialSigma, ...
    enableDepthGradientFilter,depthGradientThresholdMM,enablePointCloudPostprocess, ...
    postprocessVoxelSizeMM,enableStatisticalFilter,statisticalNumNeighbors,statisticalStdMultiplier, ...
    enableDepthOutlierFilter,depthOutlierThresholdMM,depthOutlierMADMultiplier,depthOutlierMinNeighbors};

%% ==================== Load calibration ====================
cameraData = load(cameraFile, 'cameraParams');
assert(isfield(cameraData, 'cameraParams'), ...
    'cameraParams.mat does not contain cameraParams.');
cameraParams = cameraData.cameraParams;
calibration = load(calibrationFile, 'info', 'coeffs_map', ...
    'phase_center', 'phase_scale', 'valid_mask');
assert(isfield(calibration, 'info') && calibration.info.completed, ...
    'Depth calibration is not marked completed.');

imageSize = double(cameraParams.ImageSize);
H = imageSize(1); W = imageSize(2);
mapValid = logical(calibration.valid_mask);
assert(isequal(size(mapValid), [H, W]), ...
    'Calibration valid_mask size does not match camera image size.');

groupDirs = dir(fullfile(inputRoot, 'group_*'));
groupDirs = groupDirs([groupDirs.isdir]);
assert(~isempty(groupDirs), 'No group_* directories found in %s', inputRoot);
[~, order] = sort({groupDirs.name}); groupDirs = groupDirs(order);
fprintf('Rotary input: %s\n', inputRoot);
fprintf('Groups: %d, image size: %d x %d\n', numel(groupDirs), W, H);
fprintf('Depth range: %.1f .. %.1f mm, ICP voxel: %.2f mm\n\n', ...
    minDepthMM, maxDepthMM, localVoxelSizeMM);

globalR = cell(numel(groupDirs), 1);
globalT = cell(numel(groupDirs), 1);
localClouds = cell(numel(groupDirs), 1);
globalClouds = cell(numel(groupDirs), 1);
groupStats = repmat(struct( ...
    'groupName', '', 'panAngle', NaN, 'pointCount', 0, ...
    'downsampledCount', 0, 'tagCount', 0, 'commonTagCount', 0, ...
    'tagInitialRMSE', NaN, 'icpRMSE', NaN, 'icpIterations', NaN, ...
    'tagMaxResidual', NaN, 'tagSpreadRatio', NaN, ...
    'tagWeightMin', NaN, 'tagWeightMax', NaN, ...
    'tagConfidenceStatus', '', ...
    'initialMethod', '', 'registrationStatus', '', ...
    'initialStepDeg', NaN, 'actualRotationDeg', NaN, 'referenceGroup', NaN), numel(groupDirs), 1);

%% ==================== Decode, reconstruct and register ====================
for g = 1:numel(groupDirs)
    groupName = groupDirs(g).name;
    groupPath = fullfile(inputRoot, groupName);
    fprintf('[%d/%d] %s\n', g, numel(groupDirs), groupName);
    cacheFile = fullfile(cacheDir, [groupName '.mat']);
    cacheKey = struct('version', 2, 'input', groupPath, 'options', {cacheOptions}, ...
        'images', file_signature(fullfile(groupPath,'*.bmp')), ...
        'calibration', file_signature(calibrationFile), 'camera', file_signature(cameraFile));
    cacheHit = false;
    if reuseLocalCache && isfile(cacheFile)
        cached = load(cacheFile, 'cacheKey', 'localPoints');
        cacheHit = isfield(cached,'cacheKey') && isequaln(cached.cacheKey,cacheKey) ...
            && isfield(cached,'localPoints');
        if cacheHit
            localPoints = cached.localPoints;
            fprintf('  local point cache loaded (decode skipped).\n');
        end
        clear cached;
    end
    if ~cacheHit
    absolutePhase = decode_group_phase(groupPath, H, W, minModulation, ...
        minContrast, grayConfidence, recoverGrayBoundary, ...
        recoveryPhaseGuard, removeSaturated, saturationValue);
    phaseValid = isfinite(absolutePhase);
    validMask = phaseValid & mapValid;
    fprintf('  phase valid: %d, map overlap: %d (%.2f%%)\n', ...
        nnz(phaseValid), nnz(validMask), 100 * nnz(validMask) / numel(validMask));

    [localPoints, depthMap, depthValid] = reconstruct_points(absolutePhase, validMask, calibration, ...
        cameraParams, minDepthMM, maxDepthMM, depthMode, blockRows, ~enableDepthPostprocess);
    assert(any(depthValid(:)), 'No valid reconstructed points in %s.', groupName);

    if enableDepthPostprocess
        depthOptions = struct('maskErosionRadius', depthMaskErosionRadius, ...
            'outlierFilter', enableDepthOutlierFilter, ...
            'outlierThresholdMM', depthOutlierThresholdMM, ...
            'outlierMADMultiplier', depthOutlierMADMultiplier, ...
            'outlierMinNeighbors', depthOutlierMinNeighbors, ...
            'medianFilter', enableDepthMedianFilter, ...
            'medianKernel', depthMedianKernel, ...
            'bilateralFilter', enableDepthBilateralFilter, ...
            'bilateralDegreeOfSmoothingMM', bilateralDegreeOfSmoothingMM, ...
            'bilateralSpatialSigma', bilateralSpatialSigma, ...
            'gradientFilter', enableDepthGradientFilter, ...
            'gradientThresholdMM', depthGradientThresholdMM);
        [depthMap, depthValid, depthPostprocessInfo] = ...
            postprocess_depth_maps(depthMap, depthValid, depthOptions);
        fprintf('  depth filter: boundary=%d, unsupported=%d, outliers=%d, remaining=%d\n', ...
            depthPostprocessInfo.removedByErosion, depthPostprocessInfo.removedBySupport, ...
            depthPostprocessInfo.removedByOutlier, depthPostprocessInfo.outputPixelCount);
        localPoints = rebuild_points_from_depth(depthMap, depthValid, depthMode, ...
            minDepthMM + maxDepthMM, cameraParams);
    else
        depthPostprocessInfo = struct('enabled', false);
    end

    pointOptions = struct('enable', enablePointCloudPostprocess, ...
        'voxelSizeMM', postprocessVoxelSizeMM, ...
        'statisticalFilter', enableStatisticalFilter, ...
        'numNeighbors', statisticalNumNeighbors, ...
        'stdMultiplier', statisticalStdMultiplier);
    [localPoints, pointPostprocessInfo] = postprocess_point_cloud(localPoints, pointOptions);
    assert(~isempty(localPoints), 'No points remain after filtering in %s.', groupName);
    fprintf('  local points: %d\n', size(localPoints, 1));
    if saveGroupMaps
        mapFiles = save_group_maps(groupMapOutputDir, groupName, ...
            absolutePhase, phaseValid, depthMap, depthValid, ...
            minDepthMM, maxDepthMM);
        fprintf('  maps saved: %s, %s\n', mapFiles.phasePreview, mapFiles.depthPreview);
    end
    save(cacheFile, 'cacheKey', 'localPoints', '-v7.3');
    clear absolutePhase phaseValid validMask depthMap depthValid;
    end
    if saveGroupPointClouds
        groupPointCloudFile = fullfile(groupPointCloudDir, ...
            [groupName '_postprocessed_local.ply']);
        write_binary_ply(groupPointCloudFile, single(localPoints));
        fprintf('  postprocessed local point cloud saved: %s\n', groupPointCloudFile);
    end
    localCloud = pointCloud(single(localPoints));
    if localVoxelSizeMM > 0
        localCloud = pcdownsample(localCloud, 'gridAverage', localVoxelSizeMM);
    end
    localClouds{g} = localCloud;

    groupStats(g).groupName = groupName;
    groupStats(g).panAngle = parse_pan_angle(groupName);
    groupStats(g).pointCount = size(localPoints, 1);
    groupStats(g).downsampledCount = localCloud.Count;
    fprintf('  points for fusion: %d; points for ICP: %d\n', ...
        size(localPoints, 1), localCloud.Count);
    fprintf('  marker-free registration mode\n');

    if g == 1
        Rg = eye(3); tg = [0, 0, 0];
        groupStats(g).initialMethod = 'reference group';
        groupStats(g).registrationStatus = 'reference';
    else
        try
            if autoSelectRotationAxis && g == 2
                axisCandidates = [1 0 0; 0 1 0; 0 0 1];
                axisNames = {'X', 'Y', 'Z'};
                axisRMSE = inf(3,1);
                for axisIndex = 1:3
                    try
                        [~, ~, axisRMSE(axisIndex)] = marker_free_icp( ...
                            localCloud, localClouds{g-1}, nominalStepDeg, ...
                            angleSearchHalfRangeDeg, angleSearchStepDeg, ...
                            axisCandidates(axisIndex,:), rotationDirection, ...
                            anglePriorWeight, icpMetric, icpInlierRatio, ...
                            icpMaxIterations, quality);
                    catch
                    end
                end
                [~, bestAxisIndex] = min(axisRMSE);
                if isfinite(axisRMSE(bestAxisIndex))
                    rotationAxis = axisCandidates(bestAxisIndex,:);
                end
                fprintf('  axis test: X=%.3f mm, Y=%.3f mm, Z=%.3f mm -> using %s\n', ...
                    axisRMSE(1), axisRMSE(2), axisRMSE(3), axisNames{bestAxisIndex});
            end
            referenceIndices = g-1:-1:max(1, g-maxReferenceGroupGap);
            bestReference = NaN; bestReferenceRMSE = Inf;
            bestR0 = eye(3); bestT0 = [0 0 0]; bestStep = NaN;
            bestDiagnostics = table();
            for referenceIndex = referenceIndices
                referenceGap = g - referenceIndex;
                referenceNominalStep = nominalStepDeg * referenceGap;
                referenceHalfRange = max(angleSearchHalfRangeDeg, 5 * referenceGap);
                referencePriorWeight = anglePriorWeight;
                if referenceGap > 1
                    % 多步参考必须强约束在累计角度附近，排除立方体对称面造成的假零误差。
                    referencePriorWeight = 2.0;
                end
                [candidateR0, candidateT0, candidateRMSE, candidateStep, candidateDiagnostics] = marker_free_icp( ...
                    localCloud, localClouds{referenceIndex}, referenceNominalStep, ...
                    referenceHalfRange, angleSearchStepDeg, rotationAxis, ...
                    rotationDirection, referencePriorWeight, icpMetric, ...
                    icpInlierRatio, icpMaxIterations, quality);
                candidateDiagnostics.referenceGroup = repmat(referenceIndex, height(candidateDiagnostics), 1);
                writetable(candidateDiagnostics, fullfile(outputDir, ...
                    sprintf('%s_vs_group_%03d_icp_candidates.csv', groupName, referenceIndex)));
                if isfinite(candidateRMSE) && candidateRMSE < bestReferenceRMSE
                    bestReference = referenceIndex;
                    bestReferenceRMSE = candidateRMSE;
                    bestR0 = candidateR0; bestT0 = candidateT0;
                    bestStep = candidateStep; bestDiagnostics = candidateDiagnostics;
                end
            end
            if ~isfinite(bestReference)
                referenceClouds = localClouds(referenceIndices);
                save(fullfile(outputDir, [groupName '_registration_failed.mat']), ...
                    'localCloud', 'referenceClouds', 'referenceIndices', 'quality', '-v7.3');
                error('Registration:NoReference', 'No usable reference group for %s.', groupName);
            end
            R0 = bestR0; t0 = bestT0; icpRMSE = bestReferenceRMSE;
            selectedStep = bestStep; candidateDiagnostics = bestDiagnostics;
            if ~isfinite(icpRMSE) || icpRMSE > maxRegistrationRMSE
                diagnosticFile = fullfile(outputDir, [groupName '_registration_failed.mat']);
                referenceCloud = localClouds{max(1, bestReference)};
                save(diagnosticFile, 'localCloud', 'referenceCloud', 'R0', 't0', ...
                    'candidateDiagnostics', 'rotationAxis', 'bestReference', '-v7.3');
                error('Registration:Quality', ...
                    'RMSE %.3f mm exceeds %.3f mm. Diagnostics: %s', ...
                    icpRMSE, maxRegistrationRMSE, diagnosticFile);
            end
            groupStats(g).icpRMSE = double(icpRMSE);
            groupStats(g).tagInitialRMSE = selectedStep;
            groupStats(g).icpIterations = NaN;
            groupStats(g).initialMethod = 'angle search + ICP (no markers)';
            groupStats(g).registrationStatus = 'ICP success';
            actualAngle = acosd(max(-1, min(1, (trace(R0)-1)/2)));
            groupStats(g).initialStepDeg = selectedStep;
            groupStats(g).actualRotationDeg = actualAngle;
            groupStats(g).referenceGroup = bestReference;
            fprintf('  reference: group_%03d, seed: %.2f deg, fitted rotation magnitude: %.2f deg, verified RMSE: %.3f mm\n', ...
                bestReference, selectedStep, actualAngle, double(icpRMSE));
        catch registrationError
            error('Registration:Stopped', ...
                'Stopped at %s: %s. No new merged result was written; any existing merged files belong to an earlier run.', ...
                groupName, registrationError.message);
        end
        Rg = R0 * globalR{bestReference};
        tg = t0 * globalR{bestReference} + globalT{bestReference};
    end

    globalR{g} = Rg; globalT{g} = tg;
    % ICP uses a sparse cloud, but fusion keeps the local reconstruction detail.
    globalPoints = bsxfun(@plus, double(localPoints) * Rg, tg);
    assert(all(isfinite(globalPoints(:))) && ...
        max(abs(globalPoints(:))) <= quality.maxGlobalCoordinateMM, ...
        'Global coordinates out of bounds at %s; merge aborted.', groupName);
    globalClouds{g} = single(globalPoints);
    clear globalPoints localPoints;
    fprintf('  global transform saved.\n\n');
end

%% ==================== Merge and save ====================
allPoints = vertcat(globalClouds{:});
clear globalClouds localClouds calibration mapValid;
save(fullfile(outputDir, 'registration_checkpoint.mat'), ...
    'globalR', 'globalT', 'groupStats', 'allPoints', '-v7.3');
mergedCloud = pointCloud(allPoints);
clear allPoints;
if outputVoxelSizeMM > 0
    mergedCloud = pcdownsample(mergedCloud, 'gridAverage', outputVoxelSizeMM);
end
points = double(mergedCloud.Location);

result = struct();
result.points = points;
result.groupStats = groupStats;
result.globalR = globalR;
result.globalT = globalT;
result.inputRoot = inputRoot;
result.calibrationFile = calibrationFile;
result.cameraFile = cameraFile;
result.groupPointCloudDir = groupPointCloudDir;
result.qualityChecks = quality;
result.parameters = struct('minDepthMM', minDepthMM, 'maxDepthMM', maxDepthMM, ...
    'depthMode', depthMode, 'localVoxelSizeMM', localVoxelSizeMM, ...
    'saveGroupPointClouds', saveGroupPointClouds, ...
    'outputVoxelSizeMM', outputVoxelSizeMM, ...
    'icpMaxIterations', icpMaxIterations, ...
    'icpInlierRatio', icpInlierRatio, 'icpMetric', icpMetric, ...
    'nominalStepDeg', nominalStepDeg, ...
    'angleSearchHalfRangeDeg', angleSearchHalfRangeDeg, ...
    'angleSearchStepDeg', angleSearchStepDeg, 'rotationAxis', rotationAxis, ...
    'rotationDirection', rotationDirection, 'anglePriorWeight', anglePriorWeight, ...
    'autoSelectRotationAxis', autoSelectRotationAxis, ...
    'maxReferenceGroupGap', maxReferenceGroupGap, ...
    'enableDepthPostprocess', enableDepthPostprocess, ...
    'minModulation', minModulation, 'minContrast', minContrast, ...
    'grayConfidence', grayConfidence, 'recoverGrayBoundary', recoverGrayBoundary, ...
    'depthMaskErosionRadius', depthMaskErosionRadius, ...
    'enableDepthOutlierFilter', enableDepthOutlierFilter, ...
    'depthOutlierThresholdMM', depthOutlierThresholdMM, ...
    'depthOutlierMADMultiplier', depthOutlierMADMultiplier, ...
    'depthOutlierMinNeighbors', depthOutlierMinNeighbors, ...
    'enablePointCloudPostprocess', enablePointCloudPostprocess, ...
    'postprocessVoxelSizeMM', postprocessVoxelSizeMM, ...
    'statisticalNumNeighbors', statisticalNumNeighbors, ...
    'statisticalStdMultiplier', statisticalStdMultiplier);
result.coordinateDefinition = ...
    'Reference camera coordinates of group 1; row points use P_ref=P_local*R+t.';
result.pointCount = size(points, 1);

matOutput = fullfile(outputDir, 'rotary_icp_result.mat');
save(matOutput, 'result', '-v7.3');
writetable(struct2table(groupStats), ...
    fullfile(outputDir, 'rotary_icp_registration_summary.csv'));
plyOutput = fullfile(outputDir, '1rotary_icp_pointcloud.ply');
write_binary_ply(plyOutput, single(points));

if showPreview && ~isempty(points)
    stride = max(1, ceil(size(points, 1) / previewPointCount));
    idx = 1:stride:size(points, 1);
    figure('Name', 'Rotary ICP reconstruction', 'Color', 'w');
    scatter3(points(idx,1), points(idx,2), points(idx,3), 1, points(idx,3), '.');
    axis equal; grid on; view(3); colorbar;
    xlabel('X / mm'); ylabel('Y / mm'); zlabel('Z / mm');
    title(sprintf('Rotary ICP result: %d / %d points', numel(idx), size(points,1)));
end
fprintf('\nRotary ICP reconstruction complete.\n');
fprintf('Merged points: %d\nMAT: %s\nPLY: %s\n', size(points,1), matOutput, plyOutput);
fprintf('Elapsed time: %.2f s\n', toc(totalTimer));

%% ==================== Local functions ====================
function [RBest, tBest, rmseBest, stepBest, diagnostics] = marker_free_icp(source, target, ...
    nominalStep, halfRange, stepSize, axis, direction, priorWeight, ...
    metric, inlierRatio, maxIterations, quality)
% Use a rough open-loop step only to seed ICP; no tags or marker files.
    axis = double(axis(:)).';
    axisNorm = norm(axis);
    assert(isfinite(axisNorm) && axisNorm > eps, 'rotationAxis must be finite and non-zero.');
    axis = axis / axisNorm;
    assert(direction == 1 || direction == -1, ...
        'rotationDirection must be +1 or -1.');
    assert(strcmpi(metric, 'pointToPoint'), ...
        'Axis-constrained ICP currently supports pointToPoint only.');
    offsets = -halfRange:stepSize:halfRange;
    candidates = direction * (nominalStep + offsets);
    nominalSignedStep = direction * nominalStep;
    angleBounds = sort(nominalSignedStep + [-halfRange, halfRange]);
    records = repmat(struct('seedDeg', NaN, 'rmseMM', NaN, ...
        'fittedRotationDeg', NaN, 'axisProjectedDeg', NaN, ...
        'angleErrorDeg', NaN, ...
        'score', Inf, 'translationMM', NaN, 'overlap', NaN, ...
        'verifiedRMSE', Inf, 'errorMessage', ''), numel(candidates), 1);
    rmseBest = inf; bestScore = inf;
    RBest = eye(3); tBest = [0, 0, 0]; stepBest = NaN;
    sourcePoints = double(source.Location);
    targetPoints = double(target.Location);
    for candidateIndex = 1:numel(candidates)
        step = candidates(candidateIndex);
        records(candidateIndex).seedDeg = step;
        try
            [candidateR, candidateT, rmse] = axis_constrained_icp( ...
                sourcePoints, targetPoints, axis, step, angleBounds, ...
                inlierRatio, maxIterations);
            records(candidateIndex).rmseMM = double(rmse);
            records(candidateIndex).translationMM = norm(candidateT);
            [verifiedRMSE, overlap, rejection] = validate_icp_candidate( ...
                sourcePoints, targetPoints, candidateR, candidateT, quality);
            records(candidateIndex).verifiedRMSE = verifiedRMSE;
            records(candidateIndex).overlap = overlap;
            if ~isempty(rejection)
                records(candidateIndex).errorMessage = rejection;
                continue;
            end
            fittedAngle = acosd(max(-1, min(1, (trace(candidateR)-1)/2)));
            % Same signed convention as axis_angle_matrix, applied to row points.
            skewVector = [candidateR(3,2)-candidateR(2,3), ...
                candidateR(1,3)-candidateR(3,1), candidateR(2,1)-candidateR(1,2)] / 2;
            projectedAngle = atan2d(dot(skewVector, axis), (trace(candidateR)-1)/2);
            angleError = abs(mod(projectedAngle-direction*nominalStep+180,360)-180);
            records(candidateIndex).fittedRotationDeg = fittedAngle;
            records(candidateIndex).axisProjectedDeg = projectedAngle;
            records(candidateIndex).angleErrorDeg = angleError;
            records(candidateIndex).rmseMM = double(rmse);
            if angleError > halfRange + 1e-3
                records(candidateIndex).errorMessage = 'Fitted angle outside cumulative prior bounds';
                continue;
            end
            score = verifiedRMSE + priorWeight * angleError;
            records(candidateIndex).score = score;
            if isfinite(score) && score < bestScore
                RBest = candidateR; tBest = candidateT;
                bestScore = score;
                rmseBest = verifiedRMSE;
                stepBest = step;
            end
        catch candidateError
            records(candidateIndex).errorMessage = candidateError.message;
        end
    end
    % Return Inf and diagnostic rows so other reference groups can still be tried.
    diagnostics = struct2table(records);
end

function [R, t, rmse] = axis_constrained_icp(source, target, axis, initialAngle, ...
    angleBounds, inlierRatio, maxIterations)
% Constrain ICP to the known turntable axis; optimize only its angle and translation.
    axis = double(axis(:)).';
    axisNorm = norm(axis);
    assert(isfinite(axisNorm) && axisNorm > eps, 'rotationAxis must be finite and non-zero.');
    axis = axis / axisNorm;
    sourceCenter = mean(source, 1);
    targetCenter = mean(target, 1);
    angle = min(max(initialAngle, angleBounds(1)), angleBounds(2));
    R = axis_angle_matrix(axis, angle);
    t = targetCenter - sourceCenter * R;
    rmse = inf;

    for iteration = 1:maxIterations
        moved = source * R + t;
        [targetIndex, distances] = knnsearch(target, moved);
        finiteMask = isfinite(distances) & targetIndex >= 1;
        if nnz(finiteMask) < 6
            break;
        end

        sourceIndices = find(finiteMask);
        finiteDistances = distances(finiteMask);
        [~, order] = sort(finiteDistances, 'ascend');
        keepCount = min(numel(order), max(6, ceil(inlierRatio * numel(order))));
        selected = sourceIndices(order(1:keepCount));
        matchedTarget = target(targetIndex(selected), :);
        matchedSource = source(selected, :);

        previousAngle = angle;
        previousTranslation = t;
        [angle, R, t] = fit_axis_constrained_transform( ...
            matchedSource, matchedTarget, axis, angleBounds, angle);
        residual = matchedSource * R + t - matchedTarget;
        rmse = sqrt(mean(sum(residual.^2, 2)));

        if abs(angle - previousAngle) < 1e-3 && ...
                norm(t - previousTranslation) < 1e-3
            break;
        end
    end
end

function [angle, R, t] = fit_axis_constrained_transform(source, target, ...
    axis, angleBounds, fallbackAngle)
% Least-squares rigid fit with rotation restricted to a single known axis.
    sourceCenter = mean(source, 1);
    targetCenter = mean(target, 1);
    source = source - sourceCenter;
    target = target - targetCenter;
    correlation = source' * target;
    axisColumn = axis(:);
    axisProjection = axisColumn * axisColumn';
    K = [0, -axis(3), axis(2); ...
         axis(3), 0, -axis(1); ...
        -axis(2), axis(1), 0];
    cosineCoefficient = sum(sum(correlation .* (eye(3) - axisProjection)));
    sineCoefficient = sum(sum(correlation .* K));
    if hypot(cosineCoefficient, sineCoefficient) > eps
        angle = atan2d(sineCoefficient, cosineCoefficient);
    else
        angle = fallbackAngle;
    end
    angle = min(max(angle, angleBounds(1)), angleBounds(2));
    R = axis_angle_matrix(axis, angle);
    t = targetCenter - sourceCenter * R;
end

function signature = file_signature(pattern)
    entries = dir(pattern);
    [~, order] = sort({entries.name}); entries = entries(order);
    signature = struct('names', {{entries.name}}, 'bytes', [entries.bytes], ...
        'modified', [entries.datenum]);
end

function R = axis_angle_matrix(axis, angleDeg)
    a = deg2rad(angleDeg); x=axis(1); y=axis(2); z=axis(3);
    K = [0 -z y; z 0 -x; -y x 0];
    R = eye(3) * cos(a) + (1-cos(a))*(axis(:)*axis(:).') + sin(a)*K;
end

function phase = decode_group_phase(folder, H, W, minMod, minContrast, confidence, ...
    recoverBoundary, recoveryGuard, removeSaturated, saturationValue)
    I1 = read_image(folder, 'PS1.bmp', H, W); I3 = read_image(folder, 'PS3.bmp', H, W);
    denominator = I1 - I3; satMask = true(H,W);
    if removeSaturated, satMask = I1 < saturationValue & I3 < saturationValue; end
    clear I1 I3;
    I2 = read_image(folder, 'PS2.bmp', H, W); I4 = read_image(folder, 'PS4.bmp', H, W);
    numerator = I4 - I2;
    if removeSaturated, satMask = satMask & I2 < saturationValue & I4 < saturationValue; end
    clear I2 I4;
    wrapped = mod(atan2(numerator, denominator), single(2*pi));
    modulation = single(0.5) * hypot(numerator, denominator);
    modulationMask = modulation >= minMod & modulation > 0; clear numerator denominator;

    black = read_image(folder, 'black.bmp', H, W); white = read_image(folder, 'white.bmp', H, W);
    contrast = white - black; contrastMask = contrast >= minContrast;
    referenceSat = true(H,W);
    if removeSaturated, referenceSat = black < saturationValue & white < saturationValue; end
    grayThreshold = single(confidence) .* contrast; clear black white contrast;

    binaryBit = false(H,W); halfIndex = zeros(H,W,'uint16');
    grayConfidenceMask = true(H,W); graySaturationMask = true(H,W);
    grayFailureBits = zeros(H,W,'uint8');
    for i = 1:6
        img = read_image(folder, sprintf('GC%d.bmp',i), H,W);
        inv = read_image(folder, sprintf('GC%d_inv.bmp',i), H,W);
        difference = img - inv; bit = difference > 0;
        margin = single(0.5) * abs(difference);
        pairMask = margin > max(grayThreshold,0);
        grayConfidenceMask = grayConfidenceMask & pairMask;
        grayFailureBits = bitor(grayFailureBits, uint8(~pairMask).*uint8(2^(i-1)));
        if removeSaturated, graySaturationMask = graySaturationMask & img < saturationValue & inv < saturationValue; end
        binaryBit = xor(binaryBit,bit);
        halfIndex = bitshift(halfIndex,1) + uint16(binaryBit);
        clear img inv difference bit margin pairMask;
    end
    phaseFraction = wrapped / single(2*pi);
    halfCenter = (single(halfIndex)+single(0.5))/single(2);
    k = round(halfCenter-phaseFraction);
    baseValid = modulationMask & satMask & contrastMask & referenceSat & graySaturationMask;
    strictValid = baseValid & grayConfidenceMask; recovered = false(H,W);
    if recoverBoundary
        for i = 1:6
            candidates = find(baseValid & grayFailureBits == uint8(2^(i-1)));
            q1 = double(halfIndex(candidates));
            q2 = double(bitxor(uint8(q1), uint8(2^(6-i+1)-1)));
            fraction = double(phaseFraction(candidates));
            c1 = (q1+0.5)/2-fraction; c2 = (q2+0.5)/2-fraction;
            k1 = round(c1); k2 = round(c2);
            stable = (0.5-abs(c1-k1))*2*pi > recoveryGuard & ...
                (0.5-abs(c2-k2))*2*pi > recoveryGuard;
            accepted = candidates(k1 == k2 & stable); recovered(accepted) = true;
        end
    end
    valid = strictValid | recovered;
    phase = wrapped + single(2*pi)*single(k); phase(~valid) = NaN;
end

function [depth, valid, info] = postprocess_depth_maps(depth, valid, options)
    depth = single(depth); valid = logical(valid) & isfinite(depth);
    info = struct('enabled', true, 'inputPixelCount', nnz(valid), ...
        'removedByErosion', 0, 'removedBySupport', 0, 'removedByOutlier', 0, ...
        'medianFilter', options.medianFilter, ...
        'bilateralFilter', options.bilateralFilter, 'removedByGradient', 0, ...
        'outputPixelCount', 0);
    if options.maskErosionRadius > 0
        before = nnz(valid);
        valid = imerode(valid, strel('disk', options.maskErosionRadius));
        info.removedByErosion = before - nnz(valid);
    end
    if options.outlierFilter && any(valid(:))
        [unsupported, outliers] = depth_neighbor_outliers(depth, valid, options);
        info.removedBySupport = nnz(unsupported);
        info.removedByOutlier = nnz(outliers);
        valid(unsupported | outliers) = false;
    end
    if ~any(valid(:)), depth(:) = NaN; return; end
    fillValue = median(depth(valid)); work = depth; work(~valid) = fillValue;
    if options.medianFilter
        k = options.medianKernel;
        assert(mod(k,2)==1 && k>=3, 'depthMedianKernel must be an odd number >= 3.');
        work = medfilt2(work, [k k], 'symmetric');
    end
    if options.bilateralFilter
        assert(exist('imbilatfilt','file') == 2, ...
            'Bilateral filtering requires imbilatfilt.');
        work = imbilatfilt(work, options.bilateralDegreeOfSmoothingMM, ...
            options.bilateralSpatialSigma);
    end
    if options.gradientFilter
        [gx, gy] = gradient(work);
        edgePixels = hypot(gx, gy) > options.gradientThresholdMM;
        before = nnz(valid); valid(edgePixels) = false;
        info.removedByGradient = before - nnz(valid);
    end
    depth = single(work); depth(~valid) = NaN;
    info.outputPixelCount = nnz(valid);
end

function [unsupported, outliers] = depth_neighbor_outliers(depth, valid, options)
% Compare with valid neighbors only; never fill holes or change retained depths.
% Process blocks to avoid allocating eight full-resolution neighbor images.
    [H,W] = size(depth);
    padded = nan(H+2, W+2, 'single');
    source = depth; source(~valid) = NaN;
    padded(2:H+1, 2:W+1) = source;
    unsupported = false(H,W); outliers = false(H,W);
    for firstRow = 1:128:H
        rows = firstRow:min(firstRow+127,H);
        [localRows,cols] = find(valid(rows,:));
        if isempty(localRows), continue; end
        imageRows = localRows+firstRow-1;
        centerIndices = sub2ind([H,W],imageRows,cols);
        neighbors = nan(numel(localRows),8,'single');
        n = 0;
        for dy = -1:1
            for dx = -1:1
                if dy == 0 && dx == 0, continue; end
                n = n+1;
                neighborIndices = sub2ind([H+2,W+2],imageRows+1+dy,cols+1+dx);
                neighbors(:,n) = padded(neighborIndices);
            end
        end
        support = sum(isfinite(neighbors),2) >= options.outlierMinNeighbors;
        center = median(neighbors,2,'omitnan');
        spread = median(abs(bsxfun(@minus,neighbors,center)),2,'omitnan');
        threshold = max(options.outlierThresholdMM, ...
            options.outlierMADMultiplier * 1.4826 * spread);
        unsupported(centerIndices) = ~support;
        outliers(centerIndices) = support & abs(depth(centerIndices)-center) > threshold;
    end
end

function points = rebuild_points_from_depth(depthMap, validMask, depthMode, depthReference, cameraParams)
    indices = find(validMask);
    points = zeros(numel(indices),3,'single');
    % Paired pixel coordinates, bounded batches; never build an N-by-N grid.
    for first = 1:65536:numel(indices)
        batch = first:min(first+65535,numel(indices));
        [rows,cols] = ind2sub(size(depthMap),indices(batch));
        [rayX,rayY] = normalized_rays(rows,cols,cameraParams);
        outputDepth = single(depthMap(indices(batch)));
        if strcmp(depthMode, 'near_to_far'), cameraZ = depthReference-outputDepth;
        else, cameraZ = outputDepth; end
        points(batch,:) = [cameraZ.*rayX, cameraZ.*rayY, outputDepth];
    end
end

function [filteredPoints, info] = postprocess_point_cloud(points, options)
    filteredPoints = single(points);
    info = struct('enabled', logical(options.enable), ...
        'inputPointCount', size(filteredPoints,1), ...
        'voxelSizeMM', options.voxelSizeMM, ...
        'statisticalFilter', logical(options.statisticalFilter), ...
        'numNeighbors', options.numNeighbors, ...
        'stdMultiplier', options.stdMultiplier, ...
        'removedByStatisticalFilter', 0, ...
        'outputPointCount', size(filteredPoints,1));
    if ~info.enabled || isempty(filteredPoints), return; end
    if options.voxelSizeMM > 0
        cloud = pcdownsample(pointCloud(filteredPoints), 'gridAverage', options.voxelSizeMM);
        filteredPoints = single(cloud.Location);
    end
    if options.statisticalFilter && size(filteredPoints,1) > max(3, options.numNeighbors)
        cloud = pointCloud(filteredPoints);
        [cloud, inlierIndices] = pcdenoise(cloud, ...
            'NumNeighbors', options.numNeighbors, ...
            'Threshold', options.stdMultiplier);
        filteredPoints = single(cloud.Location);
        info.removedByStatisticalFilter = info.inputPointCount - numel(inlierIndices);
    end
    info.outputPointCount = size(filteredPoints,1);
end

function [points, depthMap, depthValid] = reconstruct_points(absolutePhase, validMask, calibration, cameraParams, ...
    minDepth, maxDepth, depthMode, blockRows, buildPoints)
    [H,W] = size(absolutePhase);
    points = zeros(0,3,'single'); pointCount = 0;
    if buildPoints, points = zeros(nnz(validMask),3,'single'); end
    depthMap = nan(H, W, 'single');
    depthValid = false(H, W);
    if strcmp(depthMode,'near_to_far'), depthReference = minDepth+maxDepth; else, depthReference = NaN; end
    for rowStart = 1:blockRows:H
        rowEnd = min(H,rowStart+blockRows-1); rows = rowStart:rowEnd;
        phi = absolutePhase(rowStart:rowEnd,:); keep = validMask(rowStart:rowEnd,:);
        coeff = calibration.coeffs_map(rowStart:rowEnd,:,:);
        center = calibration.phase_center(rowStart:rowEnd,:); scale = calibration.phase_scale(rowStart:rowEnd,:);
        scaleSafe = scale; scaleSafe(~isfinite(scaleSafe) | abs(scaleSafe)<eps('single')) = 1;
        s = (phi-center)./scaleSafe;
        cameraZ = (coeff(:,:,1).*s+coeff(:,:,2)).*s+coeff(:,:,3);
        if strcmp(depthMode,'near_to_far'), depth = depthReference-cameraZ; else, depth = cameraZ; end
        keep = keep & isfinite(depth) & depth>=minDepth & depth<=maxDepth;
        depthBlock = depth;
        depthBlock(~keep) = NaN;
        depthMap(rowStart:rowEnd,:) = depthBlock;
        depthValid(rowStart:rowEnd,:) = keep;
        if buildPoints && any(keep(:))
            [pixelRows,pixelCols] = find(keep);
            [rayX,rayY] = normalized_rays(pixelRows+rowStart-1,pixelCols,cameraParams); n = nnz(keep);
            zc = cameraZ(keep); d = depth(keep);
            points(pointCount+(1:n),:) = [zc.*rayX, zc.*rayY, d]; pointCount = pointCount+n;
        end
        if rowEnd==H || mod(rowEnd,blockRows*10)==0, fprintf('  reconstruction rows: %d/%d\n',rowEnd,H); end
    end
    points = points(1:pointCount,:);
end

function files = save_group_maps(outputRoot, groupName, absolutePhase, phaseValid, ...
    depthMap, depthValid, minDepth, maxDepth)
    groupOutputDir = fullfile(outputRoot, groupName);
    if ~exist(groupOutputDir, 'dir'), mkdir(groupOutputDir); end

    phasePreview = fullfile(groupOutputDir, 'absolute_phase.png');
    depthPreview = fullfile(groupOutputDir, 'depth.png');
    phaseRaw = fullfile(groupOutputDir, 'absolute_phase_raw16.png');
    depthRaw = fullfile(groupOutputDir, 'depth_raw16.png');

    phaseForDisplay = single(absolutePhase);
    phaseForDisplay(~phaseValid | ~isfinite(phaseForDisplay)) = NaN;
    phaseValues = double(phaseForDisplay(isfinite(phaseForDisplay)));
    if isempty(phaseValues)
        phaseLimits = [0, 1];
    else
        phaseLimits = [prctile(phaseValues, 1), prctile(phaseValues, 99)];
        if phaseLimits(1) >= phaseLimits(2)
            phaseLimits = [min(phaseValues), max(phaseValues)];
        end
        if phaseLimits(1) >= phaseLimits(2), phaseLimits = phaseLimits(1) + [-0.5, 0.5]; end
    end

    fig = figure('Visible', 'off', 'Color', 'w');
    imagesc(phaseForDisplay); axis image; colorbar; caxis(phaseLimits);
    xlabel('u / pixel'); ylabel('v / pixel');
    title(sprintf('%s absolute phase / rad', groupName), 'Interpreter', 'none');
    exportgraphics(fig, phasePreview, 'Resolution', 150); close(fig);

    depthForDisplay = single(depthMap);
    depthForDisplay(~depthValid | ~isfinite(depthForDisplay)) = NaN;
    fig = figure('Visible', 'off', 'Color', 'w');
    imagesc(depthForDisplay); axis image; colorbar; caxis([minDepth, maxDepth]);
    xlabel('u / pixel'); ylabel('v / pixel');
    title(sprintf('%s depth / mm', groupName), 'Interpreter', 'none');
    exportgraphics(fig, depthPreview, 'Resolution', 150); close(fig);

    % Raw 16-bit PNGs retain numeric values: phase and depth are scaled by 100.
    write_scaled_uint16_png(phaseRaw, absolutePhase, phaseValid, 100);
    write_scaled_uint16_png(depthRaw, depthMap, depthValid, 100);
    files = struct('phasePreview', phasePreview, 'depthPreview', depthPreview, ...
        'phaseRaw', phaseRaw, 'depthRaw', depthRaw);
end

function write_scaled_uint16_png(fileName, data, validMask, scale)
    encoded = zeros(size(data), 'uint16');
    keep = validMask & isfinite(data);
    values = round(double(data(keep)) * scale) + 1;
    values = min(max(values, 1), double(intmax('uint16')));
    encoded(keep) = uint16(values);
    imwrite(encoded, fileName, 'png');
end

function [rayX,rayY] = normalized_rays(rows,cols,cameraParams)
    assert(numel(rows)==numel(cols), 'Pixel rows and columns must be paired.');
    K = single(cameraParams.IntrinsicMatrix'); radial = single(cameraParams.RadialDistortion(:)'); radial(end+1:3)=0;
    tangential = single(cameraParams.TangentialDistortion(:)'); tangential(end+1:2)=0;
    fx=K(1,1); fy=K(2,2); skew=K(1,2); cx=K(1,3); cy=K(2,3);
    u=single(cols(:)); v=single(rows(:)); yd=(v-cy)/fy; xd=(u-cx-skew*yd)/fx; x=xd; y=yd;
    for iter=1:8
        r2=x.*x+y.*y; r4=r2.*r2; rs=1+radial(1)*r2+radial(2)*r4+radial(3)*r4.*r2;
        dx=2*tangential(1).*x.*y+tangential(2).*(r2+2*x.*x);
        dy=tangential(1).*(r2+2*y.*y)+2*tangential(2).*x.*y;
        x=(xd-dx)./rs; y=(yd-dy)./rs;
    end
    rayX=x; rayY=y;
end

function data = detect_group_tags(groupPath, imageName, cameraParams, ...
    tagFamily, tagSizeMM, decimationFactor, gaussianSigma, ...
    outputRoot, groupName, saveDetectionImage, enhanceContrast, ...
    sharpenRadius, sharpenAmount)

    imageFile = fullfile(groupPath, imageName);
    assert(isfile(imageFile), 'AprilTag image is missing: %s', imageFile);
    image = imread(imageFile);
    image = enhance_tag_image(image, enhanceContrast, sharpenRadius, sharpenAmount);
    [ids, corners, poses, detectedFamilies] = readAprilTag( ...
        image, tagFamily, cameraParams, tagSizeMM, ...
        'DecimationFactor', decimationFactor, ...
        'GaussianSigma', gaussianSigma);

    rawIds = double(ids(:));
    centers = nan(numel(rawIds), 3);
    quality = nan(numel(rawIds), 1);
    for k = 1:numel(rawIds)
        try
            centers(k,:) = double(poses(k).Translation(:)).';
        catch
            centers(k,:) = [NaN, NaN, NaN];
        end
        try
            tagCorners = get_tag_corners(corners, k);
            edgeVectors = diff([tagCorners; tagCorners(1,:)], 1, 1);
            edgeLengths = sqrt(sum(edgeVectors.^2, 2));
            area = abs(polyarea(tagCorners(:,1), tagCorners(:,2)));
            shapeQuality = min(edgeLengths) / max(max(edgeLengths), eps);
            quality(k) = sqrt(max(area, eps)) * shapeQuality;
        catch
            quality(k) = NaN;
        end
    end
    good = isfinite(rawIds) & all(isfinite(centers), 2) & isfinite(quality) & quality > 0;
    data = struct('ids', rawIds(good), 'centers', centers(good,:), ...
        'quality', quality(good));

    groupOutputDir = fullfile(outputRoot, groupName);
    if ~exist(groupOutputDir, 'dir'), mkdir(groupOutputDir); end
    outputDataFile = fullfile(groupOutputDir, 'apriltag_detection.mat');
    save(outputDataFile, 'imageFile', 'tagFamily', 'tagSizeMM', ...
        'ids', 'corners', 'poses', 'detectedFamilies', 'centers', 'quality', '-v7.3');

    if saveDetectionImage
        outputImageFile = fullfile(groupOutputDir, 'apriltag_detection.png');
        render_tag_detection(image, ids, corners, poses, tagFamily, outputImageFile);
    end
end

function image = enhance_tag_image(image, enableContrast, sharpenRadius, sharpenAmount)
    % 仅用于 AprilTag 检测；相位解码仍读取原始 white.bmp。
    if ndims(image) == 3
        image = rgb2gray(image);
    end
    if enableContrast
        limits = stretchlim(image, [0.01, 0.995]);
        if limits(1) < limits(2)
            image = imadjust(image, limits, [0, 1]);
        end
    end
    if sharpenAmount > 0 && sharpenRadius > 0
        image = imsharpen(image, 'Radius', sharpenRadius, ...
            'Amount', sharpenAmount);
    end
end

function render_tag_detection(image, ids, corners, poses, tagFamily, outputFile)
    fig = figure('Visible', 'off', 'Color', 'w');
    imshow(image); hold on;
    for k = 1:numel(ids)
        tagCorners = get_tag_corners(corners, k);
        closed = [tagCorners; tagCorners(1,:)];
        center = mean(tagCorners, 1);
        plot(closed(:,1), closed(:,2), 'g-', 'LineWidth', 2);
        plot(tagCorners(:,1), tagCorners(:,2), 'ro', ...
            'MarkerSize', 5, 'LineWidth', 1, 'MarkerFaceColor', 'r');
        label = sprintf('ID %d', double(ids(k)));
        try
            translation = double(poses(k).Translation(:));
            label = sprintf('ID %d | Z %.1f mm', double(ids(k)), translation(3));
        catch
        end
        text(center(1)+6, center(2), label, 'Color', 'y', ...
            'FontSize', 10, 'FontWeight', 'bold', 'Clipping', 'on');
    end
    title(sprintf('%s: %d tags', tagFamily, numel(ids)));
    hold off; drawnow;
    exportgraphics(fig, outputFile, 'Resolution', 150);
    close(fig);
end

function tagCorners = get_tag_corners(corners, index)
    if ismatrix(corners)
        tagCorners = corners;
    else
        tagCorners = squeeze(corners(:,:,index));
    end
    assert(isequal(size(tagCorners), [4,2]), ...
        'Unexpected AprilTag corner array size.');
end

function [R,t,commonCount,rmse,ok,diagnostics] = estimate_tag_transform( ...
    source,target,minTags,maxResidual,minSpreadRatio)
    [~,ia,ib] = intersect(source.ids,target.ids);
    X = source.centers(ia,:);
    Y = target.centers(ib,:);
    commonCount = size(X,1);
    rmse = NaN;
    R = eye(3);
    t = [0,0,0];
    diagnostics = struct('maxResidual', NaN, 'spreadRatio', NaN, ...
        'weightMin', NaN, 'weightMax', NaN, 'iterations', 0, ...
        'status', 'insufficient-common-tags');
    if commonCount < minTags
        return;
    end

    % Image-space tag area and quadrilateral shape provide a detection-quality
    % proxy: large, well-shaped tags are normally localized more accurately.
    sourceQuality = source.quality(ia);
    targetQuality = target.quality(ib);
    baseWeights = sqrt(max(sourceQuality, eps) .* max(targetQuality, eps));
    baseWeights(~isfinite(baseWeights)) = 1;
    baseWeights = baseWeights / max(sum(baseWeights), eps);
    keep = true(commonCount,1);
    weights = baseWeights;
    residual = inf(commonCount,1);

    for iter = 1:5
        diagnostics.iterations = iter;
        if nnz(keep) < minTags
            diagnostics.status = 'insufficient-inliers';
            return;
        end
        Xk = X(keep,:);
        Yk = Y(keep,:);
        [R,t] = weighted_rigid_fit(Xk, Yk, weights(keep));
        residual = sqrt(sum((X*R+t-Y).^2, 2));

        center = median(residual(keep));
        robustScale = 1.4826 * median(abs(residual(keep)-center));
        robustScale = max(robustScale, 0.25);
        % Hard rejection protects against a badly decoded or mismatched tag.
        newKeep = isfinite(residual) & residual <= maxResidual;
        if nnz(newKeep) < minTags
            diagnostics.status = 'tag-residual-check-failed';
            return;
        end

        % Huber weights retain small residuals and smoothly downweight larger
        % residuals instead of letting one tag dominate the fit.
        huberU = residual / (1.345 * robustScale);
        robustWeights = ones(commonCount,1);
        large = huberU > 1;
        robustWeights(large) = 1 ./ huberU(large);
        robustWeights(~newKeep) = 0;
        newWeights = baseWeights .* robustWeights;
        if sum(newWeights) <= eps
            diagnostics.status = 'zero-confidence-weights';
            return;
        end
        newWeights = newWeights / sum(newWeights);
        if isequal(newKeep, keep) && max(abs(newWeights-weights)) < 1e-3
            weights = newWeights;
            keep = newKeep;
            break;
        end
        keep = newKeep;
        weights = newWeights;
    end

    if nnz(keep) < minTags
        diagnostics.status = 'insufficient-inliers';
        return;
    end
    [R,t] = weighted_rigid_fit(X(keep,:), Y(keep,:), weights(keep));
    residual = sqrt(sum((X*R+t-Y).^2, 2));
    keptResidual = residual(keep);
    rmse = sqrt(mean(keptResidual.^2));
    diagnostics.maxResidual = max(keptResidual);
    diagnostics.weightMin = min(weights(keep));
    diagnostics.weightMax = max(weights(keep));
    diagnostics.spreadRatio = tag_spread_ratio(X(keep,:), Y(keep,:));
    geometryOK = isfinite(diagnostics.spreadRatio) && ...
        diagnostics.spreadRatio >= minSpreadRatio;
    ok = nnz(keep) >= minTags && isfinite(rmse) && ...
        diagnostics.maxResidual <= maxResidual && geometryOK;
    if ok
        diagnostics.status = 'weighted-robust-fit-ok';
    elseif ~geometryOK
        diagnostics.status = 'tag-geometry-check-failed';
    else
        diagnostics.status = 'tag-confidence-check-failed';
    end
end

function [R,t] = weighted_rigid_fit(X,Y,weights)
    weights = weights(:);
    weights = weights / max(sum(weights), eps);
    centerX = sum(X .* weights, 1);
    centerY = sum(Y .* weights, 1);
    centeredX = X - centerX;
    centeredY = Y - centerY;
    covariance = centeredX' * bsxfun(@times, centeredY, weights);
    [U,~,V] = svd(covariance, 'econ');
    D = eye(3);
    D(3,3) = sign(det(U*V'));
    if D(3,3) == 0, D(3,3) = 1; end
    R = U * D * V';
    t = centerY - centerX * R;
end

function ratio = tag_spread_ratio(X,Y)
    sx = svd(X - mean(X,1), 'econ');
    sy = svd(Y - mean(Y,1), 'econ');
    ratioX = sx(2) / max(sx(1), eps);
    ratioY = sy(2) / max(sy(1), eps);
    ratio = min(ratioX, ratioY);
end

function tf=make_rigid_transform(R,t)
    if exist('rigid3d','class') || exist('rigid3d','file'), tf=rigid3d(R,t); else, tf=rigidtform3d(R',t); end
end
function [R,t]=rigid_parts(tf)
    if isa(tf,'rigidtform3d')
        % R is the documented premultiply matrix. Rotation is a hidden
        % compatibility property already equal to R' -- do NOT transpose it.
        R=double(tf.R)'; t=double(tf.Translation(:)).';
    elseif isprop(tf,'Rotation')
        R=double(tf.Rotation); t=double(tf.Translation(:)).';
    elseif isprop(tf,'A')
        A=double(tf.A); R=A(1:3,1:3); t=A(4,1:3);
    elseif isprop(tf,'T')
        A=double(tf.T); R=A(1:3,1:3); t=A(4,1:3);
    else
        error('Unsupported rigid transform object.');
    end
end
function angle=parse_pan_angle(name)
    token=regexp(name,'pan_(-?\d+)','tokens','once'); if isempty(token), angle=NaN; else, angle=str2double(token{1}); end
end
function img=read_image(folder,name,H,W)
    fileName=fullfile(folder,name); assert(isfile(fileName),'Missing image: %s',fileName); raw=imread(fileName);
    if ndims(raw)==3, raw=rgb2gray(raw); end, assert(isequal(size(raw),[H,W]),'Image size mismatch: %s',fileName); img=single(raw);
end
function write_binary_ply(fileName,points)
    fid=fopen(fileName,'w','ieee-le'); assert(fid>=0,'Cannot create PLY: %s',fileName); cleanup=onCleanup(@()fclose(fid)); %#ok<NASGU>
    fprintf(fid,'ply\nformat binary_little_endian 1.0\nelement vertex %d\n',size(points,1));
    fprintf(fid,'property float x\nproperty float y\nproperty float z\nend_header\n'); fwrite(fid,single(points.'),'single');
end
