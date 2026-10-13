clc;
clear;

%% ==================== 1. 参数 ====================
scriptDir = fileparts(mfilename('fullpath'));
base_folder = fullfile(scriptDir, '../image_saved/phase_to_depth');
output_folder = fullfile(scriptDir, 'depth_results');
cache_folder = fullfile(output_folder, 'phase_cache');

% 相机标定文件应放在本脚本同目录，避免依赖 MATLAB 当前工作目录。
camera_params_file = fullfile(scriptDir, 'cameraParams.mat');

squareSize = 15;                  % 棋盘格方格边长，mm
innerCorners = [10, 9];           % 实际内角点数量，允许检测结果转置为9×10
expected_squares = innerCorners + 1; % 实际棋盘：11×10个方格
min_detected_board_side = 6;      % 至少保留6×6个有效角点
min_detected_board_corners = 36;

poly_order = 2;                   % 14个Z平面优先使用二次模型，降低过拟合
block_rows = 16;                  % 内存较小用16，充足可改32或64
min_samples = 8;                 % 每像素至少有效组数
min_phase_span = 0.5;             % 最小标定相位跨度，rad
max_fit_rmse = 2.0;                % 深度-相位拟合最大RMSE，mm

min_modulation = 3;              % 四步调制幅值阈值
min_contrast = 12;               % white-black最小灰度差
gray_confidence = 0.03;          % 与dephase_onegroup一致
recover_gray_boundary = true;     % 与dephase_onegroup一致，恢复单个临界码位
recovery_phase_guard = 0.05;       % 恢复点离周期取整边界的最小相位余量，rad
remove_saturated = true;
saturation_value = 245;            % 与dephase_onegroup一致，保留安全裕量
board_margin = 0;                % 棋盘格内角点区域内缩，mm
max_reprojection_error = 10.0;    % 棋盘格重投影RMSE，pixel；长焦+纸质棋盘允许小幅检测/平面误差
 excluded_group_numbers = []; % 近距离棋盘超出视场，先排除Z0~Z2
% 不对棋盘图像做ROI裁剪：在完整原始图像上检测棋盘。
% 保留空值用于结果记录；prepare_checkerboard_points只负责角点网格匹配。
checkerboard_roi = [];

assert(min_samples >= poly_order + 1);

if ~exist(output_folder, 'dir'), mkdir(output_folder); end
if ~exist(cache_folder, 'dir'), mkdir(cache_folder); end

%% ==================== 2. 相机参数和数据目录 ====================
assert(isfile(camera_params_file), ...
    '找不到相机标定文件：%s。请将cameraParams.mat放到reconstruction_matlab目录。', ...
    camera_params_file);
load(camera_params_file, 'cameraParams');

assert(isa(cameraParams, 'cameraParameters'), ...
    'cameraParams必须是MATLAB的cameraParameters对象。');

imageSize = double(cameraParams.ImageSize);
H = imageSize(1);
W = imageSize(2);

K = cameraParams.IntrinsicMatrix';

folders = dir(fullfile(base_folder, 'Z*'));
folders = folders([folders.isdir]);

group_names = {};
group_numbers = [];

for i = 1:numel(folders)
    token = regexp(folders(i).name, '^Z(\d+)$', 'tokens', 'once');
    if ~isempty(token)
        group_names{end+1} = folders(i).name; %#ok<SAGROW>
        group_numbers(end+1) = str2double(token{1}); %#ok<SAGROW>
    end
end

[group_numbers, idx] = sort(group_numbers);
group_names = group_names(idx);
num_groups = numel(group_names);

assert(num_groups >= min_samples, '数据组数量不足。');

R_all = zeros(3, 3, num_groups);
t_all = zeros(num_groups, 3);
bounds_all = zeros(num_groups, 4);
reprojection_error = zeros(num_groups, 1);
pose_valid = ~ismember(group_numbers(:), excluded_group_numbers);
detected_board_size = zeros(num_groups, 2);
detected_board_corners = zeros(num_groups, 1);
checkerboard_grid_slots = zeros(num_groups, 1);
finite_detected_corners = zeros(num_groups, 1);
reprojection_rejected_corners = zeros(num_groups, 1);
corner_detection_method = strings(num_groups, 1);
tracking_reference_group = strings(num_groups, 1);
tracking_bidirectional_corners = nan(num_groups, 1);
tracking_geometric_inliers = nan(num_groups, 1);
phase_valid_ratio = zeros(num_groups, 1);
phase_median = nan(num_groups, 1);
phase_span = nan(num_groups, 1);
cache_files = cell(num_groups, 1);

% 最近一组完整且方向明确的90点棋盘，用于单图检测失败时的受约束跟踪。
reference_board_image = [];
reference_grid_points = [];
reference_board_size = [];
reference_group_name = "";

%% ==================== 3. 逐组求外参和绝对相位 ====================
for g = 1:num_groups
    folder = fullfile(base_folder, group_names{g});
    fprintf('[%d/%d] 处理%s\n', g, num_groups, group_names{g});

    % ---------- 棋盘格位姿 ----------
    board = imread(fullfile(folder, '18.bmp'));
    assert(size(board, 1) == H && size(board, 2) == W, ...
        '棋盘格照片尺寸不正确。');

    % 完整图像检测，不进行ROI裁剪或坐标偏移。
    [imagePoints, boardSize] = detectCheckerboardPoints(board);
    detectionMethod = "direct";
    trackingReference = "";

    % 单张图像的部分棋盘检测有时会把背景网格或边框拼入棋盘，
    % 例如真实11×10方格却返回[10 12]或[6 12]。相机标定App会依据
    % 整批图像的主棋盘尺寸，对此类结果关闭部分检测后重试。
    if isempty(imagePoints) || ...
            ~is_plausible_board_size(boardSize, expected_squares)
        firstBoardSize = boardSize;
        [retryPoints, retryBoardSize] = detectCheckerboardPoints( ...
            board, 'PartialDetections', false);
        if ~isempty(retryPoints) && ...
                is_plausible_board_size(retryBoardSize, expected_squares)
            fprintf('  部分检测尺寸[%d %d]超出真实棋盘，完整棋盘重试得到[%d %d]。\n', ...
                firstBoardSize(1), firstBoardSize(2), ...
                retryBoardSize(1), retryBoardSize(2));
            imagePoints = retryPoints;
            boardSize = retryBoardSize;
            detectionMethod = "full_retry";
        else
            [trackedPoints, trackedBoardSize, trackInfo] = ...
                track_checkerboard_from_reference( ...
                reference_board_image, board, reference_grid_points, ...
                reference_board_size);
            if trackInfo.success
                imagePoints = trackedPoints;
                boardSize = trackedBoardSize;
                detectionMethod = "tracked";
                trackingReference = reference_group_name;
                tracking_bidirectional_corners(g) = ...
                    trackInfo.bidirectionalCount;
                tracking_geometric_inliers(g) = ...
                    trackInfo.geometricInlierCount;
                fprintf(['  完整检测未得到合法棋盘；从%s跟踪：' ...
                    '双向有效=%d，几何内点=%d/%d。\n'], ...
                    reference_group_name, trackInfo.bidirectionalCount, ...
                    trackInfo.geometricInlierCount, trackInfo.referenceCount);
            else
                error('depth_phase_calibration:InvalidCheckerboardSize', ...
                    ['%s首次检测尺寸[%s]不合法，关闭部分检测仍失败，' ...
                     '并且无法从上一组完整棋盘跟踪：%s'], ...
                    group_names{g}, mat2str(firstBoardSize), trackInfo.message);
            end
        end
    end

    % 按检测器返回的合法网格直接生成世界点。完整棋盘使用全部90个角点，
    % 不再将[10 11]错误裁成[10 10]。
    inputGridPoints = imagePoints;
    [R, t, worldPoints, usedImagePoints, normalizedBoardSize, ...
        gridSlotCount, finiteDetectedCount, detectedCount, ...
        reprojectionRejectedCount, reprojection_error(g)] = ...
        prepare_checkerboard_points(inputGridPoints, boardSize, ...
        expected_squares, squareSize, cameraParams);

    assert(all(normalizedBoardSize >= min_detected_board_side) && ...
        detectedCount >= min_detected_board_corners, ...
        '%s有效角点太少：boardSize=[%d %d]，有效角点=%d。', ...
        group_names{g}, normalizedBoardSize(1), normalizedBoardSize(2), ...
        detectedCount);
    detected_board_corners(g) = detectedCount;
    checkerboard_grid_slots(g) = gridSlotCount;
    finite_detected_corners(g) = finiteDetectedCount;
    reprojection_rejected_corners(g) = reprojectionRejectedCount;
    corner_detection_method(g) = detectionMethod;
    tracking_reference_group(g) = trackingReference;
    detected_board_size(g, :) = normalizedBoardSize;
    fprintf('  棋盘尺寸：raw=[%d %d] -> used=[%d %d]。\n', ...
        boardSize(1), boardSize(2), normalizedBoardSize(1), ...
        normalizedBoardSize(2));
    fprintf(['  角点统计：网格槽位=%d，有限检测=%d，重投影内点=%d，' ...
        '重投影剔除=%d，检测缺失=%d。\n'], ...
        gridSlotCount, finiteDetectedCount, detectedCount, ...
        reprojectionRejectedCount, gridSlotCount - finiteDetectedCount);

    % 只用完整、直接识别的90点棋盘更新跟踪参考，避免逐组跟踪累积漂移。
    if detectionMethod ~= "tracked" && ...
            gridSlotCount == prod(innerCorners) && ...
            finiteDetectedCount == gridSlotCount
        reference_board_image = board;
        reference_grid_points = inputGridPoints;
        reference_board_size = boardSize;
        reference_group_name = string(group_names{g});
    end
    clear board usedImagePoints;

    world3D = [worldPoints, zeros(size(worldPoints, 1), 1)];
    camera3D = world3D * R + t;
    assert(all(camera3D(:, 3) > 0), '棋盘格位姿异常。');

    R_all(:, :, g) = R;
    t_all(g, :) = t;
    bounds_all(g, :) = [ ...
        min(worldPoints(:, 1)) + board_margin, ...
        max(worldPoints(:, 1)) - board_margin, ...
        min(worldPoints(:, 2)) + board_margin, ...
        max(worldPoints(:, 2)) - board_margin];

    if ~pose_valid(g)
        fprintf('  手动排除%s：不参与深度-相位拟合。\n', group_names{g});
        R_all(:, :, g) = NaN;
        t_all(g, :) = NaN;
        bounds_all(g, :) = NaN;
    elseif reprojection_error(g) > max_reprojection_error
        warning('depth_phase_calibration:HighReprojectionError', ...
            '%s重投影误差较大：%.3f像素。该组将被排除出深度映射，请检查棋盘平整度和相机标定。', ...
            group_names{g}, reprojection_error(g));
        pose_valid(g) = false;
        % 保留该组的相位缓存和质量记录，但令后续射线-平面求交全部无效。
        R_all(:, :, g) = NaN;
        t_all(g, :) = NaN;
        bounds_all(g, :) = NaN;
    end

    % ---------- 解码当前组绝对相位 ----------
    phaseData = decode_phase(folder, H, W, ...
        min_modulation, min_contrast, gray_confidence, ...
        recover_gray_boundary, recovery_phase_guard, ...
        remove_saturated, saturation_value);

    cache_files{g} = fullfile(cache_folder, ...
        [group_names{g}, '_phase.mat']);

    phase_valid_ratio(g) = nnz(phaseData.validMask) / numel(phaseData.validMask);
    validPhase = phaseData.absolutePhase(phaseData.validMask);
    if ~isempty(validPhase)
        phase_median(g) = median(double(validPhase), 'omitnan');
        phase_span(g) = prctile(double(validPhase), 95) - ...
            prctile(double(validPhase), 5);
    end
    fprintf('  相位有效率：%.2f%%，相位P05-P95跨度：%.4f rad\n', ...
        100 * phase_valid_ratio(g), phase_span(g));

    % 缓存只保留绝对相位矩阵，避免matfile对struct字段分块读取不兼容。
    phase = phaseData.absolutePhase;
    save(cache_files{g}, 'phase', '-v7.3');
    clear phase phaseData;

    fprintf('  重投影RMSE：%.3f像素\n', reprojection_error(g));
end

% 保存每组进入拟合前的质量摘要，便于先排除单组采集异常。
qualityTable = table(group_numbers(:), string(group_names(:)), ...
    corner_detection_method, tracking_reference_group, ...
    tracking_bidirectional_corners, tracking_geometric_inliers, ...
    detected_board_size(:, 1), detected_board_size(:, 2), ...
    checkerboard_grid_slots, finite_detected_corners, ...
    detected_board_corners, reprojection_rejected_corners, ...
    checkerboard_grid_slots - finite_detected_corners, ...
    reprojection_error, pose_valid, phase_valid_ratio, phase_median, phase_span, ...
    'VariableNames', {'ZIndex', 'Group', 'CornerDetectionMethod', ...
    'TrackingReferenceGroup', 'TrackingBidirectionalCorners', ...
    'TrackingGeometricInliers', 'DetectedBoardRows', ...
    'DetectedBoardCols', 'GridSlots', 'FiniteDetectedCorners', ...
    'ReprojectionInlierCorners', 'ReprojectionRejectedCorners', ...
    'MissingCorners', 'ReprojectionRMSE_px', 'PoseValid', ...
    'PhaseValidRatio', ...
    'PhaseMedian_rad', 'PhaseP05P95Span_rad'});
writetable(qualityTable, fullfile(output_folder, 'phase_calibration_quality.csv'));

assert(nnz(pose_valid) >= min_samples, ...
    '通过重投影误差筛选的有效标定组只有%d组，少于所需的%d组。', ...
    nnz(pose_valid), min_samples);

%% ==================== 4. 创建结果文件 ====================
result_file = fullfile(output_folder, 'depth_calibration.mat');

info = struct();
info.imageSize = [H, W];
info.squareSizeMM = squareSize;
info.innerCorners = innerCorners;
info.minDetectedBoardSide = min_detected_board_side;
info.minDetectedBoardCorners = min_detected_board_corners;
info.detectedBoardSize = detected_board_size;
info.detectedBoardCorners = detected_board_corners;
info.checkerboardGridSlots = checkerboard_grid_slots;
info.finiteDetectedCorners = finite_detected_corners;
info.reprojectionInlierCorners = detected_board_corners;
info.reprojectionRejectedCorners = reprojection_rejected_corners;
info.missingCorners = checkerboard_grid_slots - finite_detected_corners;
info.cornerDetectionMethod = corner_detection_method;
info.trackingReferenceGroup = tracking_reference_group;
info.trackingBidirectionalCorners = tracking_bidirectional_corners;
info.trackingGeometricInliers = tracking_geometric_inliers;
info.partialBoardAllowed = true;
info.poseValid = pose_valid;
info.excludedGroupNumbers = excluded_group_numbers;
info.checkerboardROI = checkerboard_roi;
info.groupNames = group_names;
info.groupNumbers = group_numbers;
info.polyOrder = poly_order;
info.minSamples = min_samples;
info.phaseUnit = 'rad';
info.depthUnit = 'mm';
info.depthDefinition = 'Camera optical-axis Z';
info.model = 's=(phase-phase_center)/phase_scale; Z=polyval(coeffs,s)';
info.coefficientOrder = 'Descending powers';
info.completed = false;
info.minModulation = min_modulation;
info.minContrast = min_contrast;
info.grayConfidence = gray_confidence;
info.minPhaseSpan = min_phase_span;
info.maxFitRMSE = max_fit_rmse;
info.cameraParamsFile = camera_params_file;
info.saturationValue = saturation_value;
info.recoverGrayBoundary = recover_gray_boundary;
info.recoveryPhaseGuard = recovery_phase_guard;
info.phaseValidRatio = phase_valid_ratio;
info.phaseMedian = phase_median;
info.phaseSpanP05P95 = phase_span;

save(result_file, 'info', 'cameraParams', ...
    'R_all', 't_all', 'bounds_all', 'reprojection_error', '-v7.3');

out = matfile(result_file, 'Writable', true);

% 在磁盘上预分配，不在内存中创建完整结果数组
out.coeffs_map(H, W, poly_order+1) = single(NaN);
out.phase_center(H, W) = single(NaN);
out.phase_scale(H, W) = single(NaN);
out.phase_min(H, W) = single(NaN);
out.phase_max(H, W) = single(NaN);
out.fit_rmse(H, W) = single(NaN);
out.sample_count(H, W) = uint16(0);
out.valid_mask(H, W) = false;

readers = cell(num_groups, 1);
for g = 1:num_groups
    readers{g} = matfile(cache_files{g});
end

%% ==================== 5. 分块求真实深度并拟合 ====================
valid_total = 0;

for row_start = 1:block_rows:H
    row_end = min(row_start + block_rows - 1, H);
    rows = row_start:row_end;
    h = numel(rows);
    n = h * W;

    % 当前块原始相机像素对应的去畸变射线
    [u, v] = meshgrid(1:W, rows);
    points = undistort_points_fast([u(:), v(:)], cameraParams);

    rays = K \ [points'; ones(1, n)];
    rays = rays ./ rays(3, :);

    rx = rays(1, :)';
    ry = rays(2, :)';
    clear u v points rays;

    % 仅存当前块所有深度组的样本
    P = nan(n, num_groups, 'single');
    Z = nan(n, num_groups, 'single');

    for g = 1:num_groups
        reader = readers{g};
        block = reader.phase(row_start:row_end, 1:W);
        phi = block(:);

        R = R_all(:, :, g);
        t = t_all(g, :);
        bounds = bounds_all(g, :);

        % 棋盘格平面：normal' * Xcamera = offset
        normal = R(3, :)';
        offset = t * normal;

        denominator = normal(1)*rx + normal(2)*ry + normal(3);
        depth = offset ./ denominator;

        % 世界坐标，用于限制棋盘格实际覆盖范围
        % Xworld = (Xcamera-t)*R'
        xc = depth .* rx - t(1);
        yc = depth .* ry - t(2);
        zc = depth - t(3);

        wx = R(1,1)*xc + R(1,2)*yc + R(1,3)*zc;
        wy = R(2,1)*xc + R(2,2)*yc + R(2,3)*zc;

        valid = isfinite(phi) & isfinite(depth) & depth > 0 & ...
            abs(denominator) > 1e-10 & ...
            wx >= bounds(1) & wx <= bounds(2) & ...
            wy >= bounds(3) & wy <= bounds(4);

        P(valid, g) = phi(valid);
        Z(valid, g) = single(depth(valid));
    end

    % 批量拟合，无需逐像素调用polyfit
    [C, mu, scale, pmin, pmax, rmse, count, valid] = ...
        fit_block(P, Z, poly_order, min_samples, min_phase_span, max_fit_rmse);

    out.coeffs_map(row_start:row_end, 1:W, 1:poly_order+1) = ...
        reshape(C, h, W, poly_order+1);

    out.phase_center(row_start:row_end, 1:W) = reshape(mu, h, W);
    out.phase_scale(row_start:row_end, 1:W) = reshape(scale, h, W);
    out.phase_min(row_start:row_end, 1:W) = reshape(pmin, h, W);
    out.phase_max(row_start:row_end, 1:W) = reshape(pmax, h, W);
    out.fit_rmse(row_start:row_end, 1:W) = reshape(rmse, h, W);
    out.sample_count(row_start:row_end, 1:W) = reshape(count, h, W);
    out.valid_mask(row_start:row_end, 1:W) = reshape(valid, h, W);

    valid_total = valid_total + nnz(valid);

    if mod(ceil(row_start/block_rows), 10) == 0 || row_end == H
        fprintf('拟合进度：%d/%d行\n', row_end, H);
    end
end

%% ==================== 6. 完成并清理缓存 ====================
info.completed = true;
info.validPixelCount = valid_total;
info.validPixelRatio = valid_total / (H*W);
out.info = info;

clear readers reader out;

for g = 1:num_groups
    delete(cache_files{g});
end

fprintf('\n标定完成，有效像素比例：%.2f%%\n', ...
    100 * info.validPixelRatio);
fprintf('结果：%s\n', result_file);

%% ==================== 函数：相位解码 ====================
function phase = decode_phase(folder, H, W, minMod, minContrast, confidence, ...
    recoverBoundary, recoveryGuard, removeSaturated, saturationValue)

    % 四步相移：分对读取，减少同时驻留的图像
    I1 = read_image(folder, 'PS1.bmp', H, W);
    I3 = read_image(folder, 'PS3.bmp', H, W);
    den = I1 - I3;
    phaseSaturationMask = true(H, W);
    if removeSaturated
        phaseSaturationMask = I1 < saturationValue & I3 < saturationValue;
    end
    clear I1 I3;

    I2 = read_image(folder, 'PS2.bmp', H, W);
    I4 = read_image(folder, 'PS4.bmp', H, W);
    num = I4 - I2;
    if removeSaturated
        phaseSaturationMask = phaseSaturationMask & ...
            I2 < saturationValue & I4 < saturationValue;
    end
    clear I2 I4;

    modulation = single(0.5) * hypot(num, den);
    modulationMask = modulation >= minMod & modulation > 0;
    phase = mod(atan2(num, den), single(2*pi));
    clear num den;

    % 黑白参考：逐像素阈值和可靠性判断
    black = read_image(folder, 'black.bmp', H, W);
    white = read_image(folder, 'white.bmp', H, W);

    contrast = white - black;
    contrastMask = contrast >= minContrast;
    referenceSaturationMask = true(H, W);
    if removeSaturated
        referenceSaturationMask = black < saturationValue & ...
            white < saturationValue;
    end
    grayMarginThreshold = single(confidence) .* contrast;
    clear black white;

    % GC1为最高位，GC6为最低位；每一位使用互补图像成对判定。
    binaryBit = false(H, W);
    halfPeriodIndex = zeros(H, W, 'uint16');
    grayConfidenceMask = true(H, W);
    graySaturationMask = true(H, W);
    grayFailureBits = zeros(H, W, 'uint8');
    grayMargin = inf(H, W, 'single');

    for i = 1:6
        img = read_image(folder, sprintf('GC%d.bmp', i), H, W);
        inv = read_image(folder, sprintf('GC%d_inv.bmp', i), H, W);
        grayDifference = img - inv;
        grayBit = grayDifference > 0;
        currentMargin = single(0.5) * abs(grayDifference);
        grayMargin = min(grayMargin, currentMargin);
        pairMask = currentMargin > max(grayMarginThreshold, 0);
        grayConfidenceMask = grayConfidenceMask & pairMask;
        grayFailureBits = bitor(grayFailureBits, ...
            uint8(~pairMask) .* uint8(2^(i-1)));
        if removeSaturated
            graySaturationMask = graySaturationMask & ...
                img < saturationValue & inv < saturationValue;
        end

        binaryBit = xor(binaryBit, grayBit);
        halfPeriodIndex = bitshift(halfPeriodIndex, 1) + uint16(binaryBit);
        clear img inv grayDifference grayBit currentMargin pairMask;
    end
    clear binaryBit grayMarginThreshold;

    % 六位联合编码的半周期辅助判定，与dephase_onegroup完全一致。
    phaseFraction = phase / single(2*pi);
    halfPeriodCenter = (single(halfPeriodIndex) + single(0.5)) / single(2);
    k = round(halfPeriodCenter - phaseFraction);

    baseValidMask = modulationMask & phaseSaturationMask & ...
        contrastMask & referenceSaturationMask & graySaturationMask;
    strictValidMask = baseValidMask & grayConfidenceMask;
    recoveredMask = false(H, W);
    if recoverBoundary
        for i = 1:6
            candidatePixels = find(baseValidMask & ...
                grayFailureBits == uint8(2^(i-1)));
            q1 = double(halfPeriodIndex(candidatePixels));
            q2 = double(bitxor(uint8(q1), uint8(2^(6-i+1)-1)));
            fraction = phaseFraction(candidatePixels);
            center1 = (q1 + 0.5) / 2 - fraction;
            center2 = (q2 + 0.5) / 2 - fraction;
            k1 = round(center1);
            k2 = round(center2);
            stable = (0.5 - abs(center1-k1))*2*pi > recoveryGuard & ...
                     (0.5 - abs(center2-k2))*2*pi > recoveryGuard;
            accepted = candidatePixels(k1 == k2 & stable);
            recoveredMask(accepted) = true;
        end
    end
    validMask = strictValidMask | recoveredMask;

    wrappedPhase = phase;
    absolutePhase = wrappedPhase + single(2*pi)*k;
    absolutePhase(~validMask) = NaN;
    phase = struct();
    phase.validMask = validMask;
    phase.strictValidMask = strictValidMask;
    phase.recoveredMask = recoveredMask;
    phase.absolutePhase = absolutePhase;
end

%% ==================== 函数：棋盘角点对称匹配 ====================
function [bestR, bestT, bestWorldPoints, bestImagePoints, usedBoardSize, ...
    gridSlotCount, finiteCount, bestCount, rejectedCount, bestError] = ...
    prepare_checkerboard_points( ...
    imagePoints, boardSize, expectedSquares, squareSize, cameraParams)

    assert(is_plausible_board_size(boardSize, expectedSquares), ...
        '检测棋盘尺寸[%d %d]与真实棋盘[%d %d]不兼容。', ...
        boardSize(1), boardSize(2), expectedSquares(1), expectedSquares(2));
    assert(size(imagePoints, 1) == prod(boardSize - 1), ...
        'detectCheckerboardPoints返回的点数与boardSize不一致。');

    gridSlotCount = size(imagePoints, 1);
    candidateWorldAll = generateCheckerboardPoints(boardSize, squareSize);
    finiteMask = all(isfinite(imagePoints), 2);
    finiteCount = nnz(finiteMask);
    assert(finiteCount >= 36, ...
        '棋盘有效角点只有%d个，少于位姿计算所需的36个。', finiteCount);

    candidateImage = imagePoints(finiteMask, :);
    candidateWorld = candidateWorldAll(finiteMask, :);
    [bestR, bestT, bestWorldPoints, bestError, inlierMask] = ...
        estimate_extrinsics_with_symmetry( ...
        candidateImage, candidateWorld, cameraParams);
    bestImagePoints = candidateImage(inlierMask, :);
    bestCount = nnz(inlierMask);
    rejectedCount = finiteCount - bestCount;
    usedBoardSize = boardSize;
end

function valid = is_plausible_board_size(boardSize, expectedSquares)
    % A partial detection may be smaller than the physical board, but it
    % cannot contain more rows or columns than the board in either orientation.
    valid = isnumeric(boardSize) && numel(boardSize) == 2 && ...
        all(isfinite(boardSize)) && all(boardSize >= 2) && ...
        (all(boardSize <= expectedSquares) || ...
         all(boardSize <= fliplr(expectedSquares)));
end

%% ==================== 函数：从上一组完整棋盘跟踪角点 ====================
function [trackedGrid, boardSize, info] = ...
    track_checkerboard_from_reference( ...
    referenceImage, currentImage, referenceGrid, referenceBoardSize)

    trackedGrid = zeros(0, 2);
    boardSize = zeros(0, 2);
    info = struct( ...
        'success', false, ...
        'message', '', ...
        'referenceCount', 0, ...
        'bidirectionalCount', 0, ...
        'geometricInlierCount', 0);

    if isempty(referenceImage) || isempty(referenceGrid) || ...
            isempty(referenceBoardSize)
        info.message = '此前没有完整且合法的90点棋盘可作为跟踪参考。';
        return;
    end

    expectedCount = prod(referenceBoardSize - 1);
    if size(referenceGrid, 1) ~= expectedCount
        info.message = sprintf( ...
            '参考角点数%d与参考棋盘尺寸%s不一致。', ...
            size(referenceGrid, 1), mat2str(referenceBoardSize));
        return;
    end

    finiteReference = all(isfinite(referenceGrid), 2);
    referencePoints = double(referenceGrid(finiteReference, :));
    info.referenceCount = size(referencePoints, 1);
    minimumInliers = max(36, ceil(0.70 * info.referenceCount));
    if info.referenceCount < minimumInliers
        info.message = sprintf( ...
            '参考棋盘只有%d个有限角点，少于所需的%d个。', ...
            info.referenceCount, minimumInliers);
        return;
    end

    referenceGray = prepare_tracking_image(referenceImage);
    currentGray = prepare_tracking_image(currentImage);

    tracker = [];
    try
        tracker = vision.PointTracker( ...
            'MaxBidirectionalError', 2.0, ...
            'NumPyramidLevels', 4, ...
            'BlockSize', [31, 31], ...
            'MaxIterations', 40);
        initialize(tracker, referencePoints, referenceGray);
        [candidatePoints, pointValid] = tracker(currentGray);
        release(tracker);
        tracker = [];
    catch exception
        if ~isempty(tracker)
            try
                release(tracker);
            catch
            end
        end
        info.message = sprintf('双向光流跟踪失败：%s', exception.message);
        return;
    end

    pointValid = pointValid(:) & all(isfinite(candidatePoints), 2);
    info.bidirectionalCount = nnz(pointValid);
    if info.bidirectionalCount < minimumInliers
        info.message = sprintf( ...
            '双向光流只保留%d/%d个角点，少于所需的%d个。', ...
            info.bidirectionalCount, info.referenceCount, minimumInliers);
        return;
    end

    matchedReference = referencePoints(pointValid, :);
    matchedCurrent = double(candidatePoints(pointValid, :));
    try
        if exist('estgeotform2d', 'file') == 2
            [~, geometricInliers, status] = estgeotform2d( ...
                matchedReference, matchedCurrent, 'projective', ...
                'MaxDistance', 2.5, 'Confidence', 99.9, ...
                'MaxNumTrials', 5000);
            if status ~= 0
                info.message = sprintf( ...
                    '单应性RANSAC失败，状态码=%d。', status);
                return;
            end
        else
            [~, geometricInliers] = estimateGeometricTransform2D( ...
                matchedReference, matchedCurrent, 'projective', ...
                'MaxDistance', 2.5, 'Confidence', 99.9, ...
                'MaxNumTrials', 5000);
        end
    catch exception
        info.message = sprintf('单应性RANSAC失败：%s', exception.message);
        return;
    end

    geometricInliers = logical(geometricInliers(:));
    if numel(geometricInliers) ~= info.bidirectionalCount
        info.message = '单应性RANSAC返回的内点掩膜长度不正确。';
        return;
    end
    info.geometricInlierCount = nnz(geometricInliers);
    if info.geometricInlierCount < minimumInliers
        info.message = sprintf( ...
            '单应性检验只保留%d/%d个角点，少于所需的%d个。', ...
            info.geometricInlierCount, info.referenceCount, minimumInliers);
        return;
    end

    trackedGrid = nan(size(referenceGrid));
    referenceIndices = find(finiteReference);
    trackedReferenceIndices = referenceIndices(pointValid);
    acceptedIndices = trackedReferenceIndices(geometricInliers);
    trackedGrid(acceptedIndices, :) = matchedCurrent(geometricInliers, :);
    boardSize = referenceBoardSize;
    info.success = true;
    info.message = '跟踪成功。';
end

function gray = prepare_tracking_image(image)
    if ndims(image) == 3
        gray = rgb2gray(image);
    else
        gray = image;
    end

    % 每组独立拉伸灰度，减弱玻璃基底反光引起的整体亮度变化。
    gray = im2uint8(mat2gray(gray));
    lowHigh = stretchlim(gray, [0.01, 0.99]);
    if lowHigh(2) > lowHigh(1)
        gray = imadjust(gray, lowHigh, []);
    end
end

function [bestR, bestT, bestWorldPoints, bestError, bestInlierMask] = ...
    estimate_extrinsics_with_symmetry(imagePoints, worldPoints, cameraParams)

    assert(size(imagePoints, 1) == size(worldPoints, 1) && ...
        all(isfinite(imagePoints(:))) && all(isfinite(worldPoints(:))), ...
        '棋盘图像点和世界点必须一一对应且为有限值。');

    x = worldPoints(:, 1);
    y = worldPoints(:, 2);
    xMax = max(x);
    yMax = max(y);

    % 棋盘编号的常见8种二维对称关系。对平面姿态而言，
    % 原点平移和轴翻转不会改变棋盘所在的物理平面。
    candidates = {
        [ x,       y      ]
        [ xMax-x,  y      ]
        [ x,       yMax-y ]
        [ xMax-x,  yMax-y ]
        [ y,       x      ]
        [ yMax-y,  x      ]
        [ y,       xMax-x ]
        [ yMax-y,  xMax-x ]};

    bestError = inf;
    bestR = [];
    bestT = [];
    bestWorldPoints = [];
    bestInlierMask = false(size(imagePoints, 1), 1);

    for k = 1:numel(candidates)
        candidateWorld = candidates{k};
        inlierMask = true(size(imagePoints, 1), 1);
        try
            % 迭代剔除少量误检角点。至少保留75%的点，避免把错误
            % 棋盘整体“拟合”成低误差的错误姿态。
            for iter = 1:4
                [R, t] = extrinsics(imagePoints(inlierMask, :), ...
                    candidateWorld(inlierMask, :), cameraParams);
                candidateWorld3D = [candidateWorld(inlierMask, :), ...
                    zeros(nnz(inlierMask), 1)];
                projected = worldToImage(cameraParams, R, t, candidateWorld3D, ...
                    'ApplyDistortion', true);
                residual = sqrt(sum((projected - imagePoints(inlierMask, :)).^2, 2));
                center = median(residual);
                robustScale = 1.4826 * median(abs(residual - center));
                threshold = max(1.0, center + 3.0 * max(robustScale, 0.1));
                localKeep = residual <= threshold;
                minKeep = max(36, ceil(0.75 * numel(residual)));
                if nnz(localKeep) < minKeep
                    [~, order] = sort(residual, 'ascend');
                    localKeep = false(size(residual));
                    localKeep(order(1:minKeep)) = true;
                end
                indices = find(inlierMask);
                newMask = false(size(inlierMask));
                newMask(indices(localKeep)) = true;
                if isequal(newMask, inlierMask)
                    break;
                end
                inlierMask = newMask;
            end

            [R, t] = extrinsics(imagePoints(inlierMask, :), ...
                candidateWorld(inlierMask, :), cameraParams);
            candidateWorld3D = [candidateWorld(inlierMask, :), ...
                zeros(nnz(inlierMask), 1)];
            projected = worldToImage(cameraParams, R, t, candidateWorld3D, ...
                'ApplyDistortion', true);
            reprojection = projected - imagePoints(inlierMask, :);
            error = sqrt(mean(sum(reprojection.^2, 2)));
            if isfinite(error) && error < bestError
                bestError = error;
                bestR = R;
                bestT = t;
                bestWorldPoints = candidateWorld(inlierMask, :);
                bestInlierMask = inlierMask;
            end
        catch
            % 某个对称关系无法求解时，继续尝试其他关系。
        end
    end

    assert(~isempty(bestR), ...
        '所有棋盘角点对称关系都无法计算外参。');
end

function undistorted = undistort_points_fast(points, cameraParams)
    % 直接反解Brown-Conrady畸变，避免cameraParameters版本的
    % undistortPoints为每个大点集构造有限差分雅可比。
    K = double(cameraParams.IntrinsicMatrix');
    radial = double(cameraParams.RadialDistortion(:)');
    tangential = double(cameraParams.TangentialDistortion(:)');
    radial(end+1:3) = 0;
    tangential(end+1:2) = 0;

    fx = K(1, 1);
    fy = K(2, 2);
    skew = K(1, 2);
    cx = K(1, 3);
    cy = K(2, 3);

    xd = (double(points(:, 1)) - cx - skew * ...
        (double(points(:, 2)) - cy) / fy) / fx;
    yd = (double(points(:, 2)) - cy) / fy;
    x = xd;
    y = yd;

    % 固定次数的Newton近似足以达到亚像素精度，且全程向量化。
    for iter = 1:8
        r2 = x .* x + y .* y;
        radialScale = 1 + radial(1) * r2 + radial(2) * r2 .* r2 + ...
            radial(3) * r2 .* r2 .* r2;
        deltaX = 2 * tangential(1) .* x .* y + ...
            tangential(2) .* (r2 + 2 * x .* x);
        deltaY = tangential(1) .* (r2 + 2 * y .* y) + ...
            2 * tangential(2) .* x .* y;
        x = (xd - deltaX) ./ radialScale;
        y = (yd - deltaY) ./ radialScale;
    end

    undistorted = zeros(size(points), 'like', points);
    undistorted(:, 1) = fx * x + skew * y + cx;
    undistorted(:, 2) = fy * y + cy;
end

%% ==================== 函数：读取8位灰度图 ====================
function img = read_image(folder, name, H, W)
    file = fullfile(folder, name);
    assert(isfile(file), '缺少文件：%s', file);

    raw = imread(file);
    if ndims(raw) == 3
        raw = rgb2gray(raw);
    end

    assert(isa(raw, 'uint8') && isequal(size(raw), [H, W]), ...
        '图像必须为4096×3000的8位图像：%s', file);

    img = single(raw);
end

%% ==================== 函数：批量多项式拟合 ====================
function [C, mu, scale, pmin, pmax, rmse, count, validFit] = ...
    fit_block(P, Z, degree, minSamples, minSpan, maxRmse)

    [n, groups] = size(P);
    m = degree + 1;
    good = isfinite(P) & isfinite(Z);
    count = uint16(sum(good, 2));

    % 每像素相位归一化到约[-1,1]
    tmp = P;
    tmp(~good) = inf;
    pmin = double(min(tmp, [], 2));

    tmp = P;
    tmp(~good) = -inf;
    pmax = double(max(tmp, [], 2));
    clear tmp;

    mu = (pmin+pmax)/2;
    scale = (pmax-pmin)/2;

    validFit = double(count) >= minSamples & ...
        isfinite(scale) & 2*scale >= minSpan;

    mu(~validFit) = 0;
    scale(~validFit) = 1;

    % 深度中心化，减少数值消减
    tempZ = double(Z);
    tempZ(~good) = 0;
    zmean = sum(tempZ, 2) ./ max(double(count), 1);
    clear tempZ;

    % 双精度累加正规方程
    % 内部按升幂排列：1,s,s^2,...
    A = zeros(n, m, m);
    b = zeros(n, m);

    for g = 1:groups
        ok = good(:, g);
        s = (double(P(:, g))-mu)./scale;
        y = double(Z(:, g))-zmean;
        s(~ok) = 0;
        y(~ok) = 0;

        powers = ones(n, 2*degree+1);
        for j = 2:2*degree+1
            powers(:, j) = powers(:, j-1).*s;
        end
        powers(~ok, :) = 0;

        for i = 1:m
            b(:, i) = b(:, i) + powers(:, i).*y;
            for j = 1:m
                A(:, i, j) = A(:, i, j) + powers(:, i+j-1);
            end
        end
    end

    % 批量Cholesky：循环只涉及3或4个系数，不逐像素循环
    L = zeros(n, m, m);

    for i = 1:m
        for j = 1:i
            value = A(:, i, j);

            for k = 1:j-1
                value = value - L(:, i, k).*L(:, j, k);
            end

            if i == j
                % 剔除不正定或接近退化的样本分布
                stable = isfinite(value) & ...
                    value > 1e-10*max(A(:, i, i), 1);

                validFit = validFit & stable;
                value(~stable) = 1;
                L(:, i, j) = sqrt(value);
            else
                L(:, i, j) = value./L(:, j, j);
            end
        end
    end

    % 前代、回代
    y = zeros(n, m);
    c = zeros(n, m);

    for i = 1:m
        value = b(:, i);
        for j = 1:i-1
            value = value-L(:, i, j).*y(:, j);
        end
        y(:, i) = value./L(:, i, i);
    end

    for i = m:-1:1
        value = y(:, i);
        for j = i+1:m
            value = value-L(:, j, i).*c(:, j);
        end
        c(:, i) = value./L(:, i, i);
    end

    c(:, 1) = c(:, 1)+zmean;

    % 使用最终保存精度的系数计算残差
    c = double(single(c));
    squaredError = zeros(n, 1);

    for g = 1:groups
        s = (double(P(:, g))-mu)./scale;
        prediction = c(:, m);

        for j = m-1:-1:1
            prediction = prediction.*s+c(:, j);
        end

        residual = prediction-double(Z(:, g));
        residual(~good(:, g)) = 0;
        squaredError = squaredError+residual.^2;
    end

    rmse = sqrt(squaredError./max(double(count), 1));
    validFit = validFit & all(isfinite(c), 2) & isfinite(rmse) & ...
        rmse <= maxRmse;

    % 输出按polyval要求的降幂排列
    C = single(c(:, end:-1:1));
    mu = single(mu);
    scale = single(scale);
    pmin = single(pmin);
    pmax = single(pmax);
    rmse = single(rmse);

    C(~validFit, :) = NaN;
    mu(~validFit) = NaN;
    scale(~validFit) = NaN;
    pmin(~validFit) = NaN;
    pmax(~validFit) = NaN;
    rmse(~validFit) = NaN;
end
