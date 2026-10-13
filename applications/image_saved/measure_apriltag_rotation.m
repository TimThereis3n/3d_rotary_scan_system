%% measure_apriltag_rotation.m
% Detect AprilTags in 1.png and 2.png and estimate the rigid rotation.
% The estimate uses common tag centers reconstructed in the camera frame.

clc;
scriptDir = fileparts(mfilename('fullpath'));

%% Parameters
imageBefore = fullfile(scriptDir, '1.png');
imageAfter = fullfile(scriptDir, '2.png');
cameraFile = fullfile(scriptDir, '..', 'reconstruction_matlab', 'cameraParams.mat');
tagFamily = 'tag36h11';
tagSizeMM = 15;
decimationFactor = 1;
gaussianSigma = 0;
maxResidualMM = 5;
minCommonTags = 3;

assert(isfile(imageBefore), 'Missing image: %s', imageBefore);
assert(isfile(imageAfter), 'Missing image: %s', imageAfter);
assert(isfile(cameraFile), 'Missing camera calibration: %s', cameraFile);

data = load(cameraFile, 'cameraParams');
assert(isfield(data, 'cameraParams'), ...
    'cameraParams.mat does not contain cameraParams.');
cameraParams = data.cameraParams;

fprintf('AprilTag family: %s, tag size: %.3f mm\n', tagFamily, tagSizeMM);
before = detectTags(imageBefore, cameraParams, tagFamily, tagSizeMM, ...
    decimationFactor, gaussianSigma);
after = detectTags(imageAfter, cameraParams, tagFamily, tagSizeMM, ...
    decimationFactor, gaussianSigma);

fprintf('1.png: %d tags', numel(before.ids));
fprintf(' [%s]\n', joinIds(before.ids));
fprintf('2.png: %d tags', numel(after.ids));
fprintf(' [%s]\n', joinIds(after.ids));

[commonIds, ia, ib] = intersect(before.ids, after.ids, 'stable');
X = before.centers(ia, :);
Y = after.centers(ib, :);
valid = all(isfinite(X), 2) & all(isfinite(Y), 2);
commonIds = commonIds(valid);
X = X(valid, :);
Y = Y(valid, :);

% Prefer a 3D center fit when there are enough non-collinear tags. If only
% one or two common tags survive detection, compare their pose rotations.
centerFitOK = size(X, 1) >= minCommonTags && ...
    rank(X - mean(X, 1)) >= 2;
if centerFitOK
    [R, t, inlierMask, residualMM] = fitRigidTransform(X, Y, maxResidualMM);
    angleDeg = rotationAngleDeg(R);
    axis = rotationAxis(R, angleDeg);
    method = '3D tag-center rigid fit';
    angleSamplesDeg = angleDeg;
    angleSpreadDeg = NaN;
else
    [R, angleSamplesDeg, axes, poseMask] = comparePoseRotations( ...
        before, after, ia(valid), ib(valid));
    assert(any(poseMask), ...
        'Common tags were detected, but no valid pose rotations were returned.');
    angleDeg = median(angleSamplesDeg(poseMask));
    axis = averageAxes(axes(poseMask, :));
    t = [NaN NaN NaN];
    inlierMask = poseMask;
    residualMM = nan(size(commonIds));
    method = 'common-tag pose rotation fallback';
    angleSpreadDeg = percentile(abs(angleSamplesDeg(poseMask) - angleDeg), 95);
end

fprintf('\nRotation method: %s\n', method);
fprintf('Common tags detected: %d\n', numel(commonIds));
fprintf('Tags used: %s\n', joinIds(commonIds(inlierMask)));
if centerFitOK
    fprintf('Rigid transform RMSE: %.4f mm\n', ...
        sqrt(mean(residualMM(inlierMask).^2)));
    fprintf('Rigid transform P95: %.4f mm\n', percentile(residualMM(inlierMask), 95));
else
    fprintf('Per-tag pose rotation angles: %s deg\n', ...
        strtrim(sprintf('%.6f ', angleSamplesDeg(poseMask))));
    fprintf('Pose-angle P95 deviation from median: %.6f deg\n', angleSpreadDeg);
end
fprintf('Rotation angle magnitude: %.6f deg\n', angleDeg);
fprintf('Rotation axis in camera coordinates: [%.6f %.6f %.6f]\n', axis);
fprintf('Translation: [%.4f %.4f %.4f] mm\n', t);

result = struct();
result.imageBefore = imageBefore;
result.imageAfter = imageAfter;
result.cameraFile = cameraFile;
result.tagFamily = tagFamily;
result.tagSizeMM = tagSizeMM;
result.detectedIdsBefore = before.ids;
result.detectedIdsAfter = after.ids;
result.commonIds = commonIds;
result.inlierIds = commonIds(inlierMask);
result.rotationMatrix = R;
result.translationMM = t;
result.rotationAxisCamera = axis;
result.rotationAngleDeg = angleDeg;
result.rotationMethod = method;
result.poseAngleSamplesDeg = angleSamplesDeg;
result.poseAngleP95DeviationDeg = angleSpreadDeg;
result.residualMM = residualMM;
result.inlierMask = inlierMask;
result.centersBeforeMM = X;
result.centersAfterMM = Y;

resultMat = fullfile(scriptDir, 'apriltag_rotation_result.mat');
save(resultMat, 'result', 'before', 'after', '-v7.3');

if centerFitOK
    rmseMM = sqrt(mean(residualMM(inlierMask).^2));
    p95MM = percentile(residualMM(inlierMask), 95);
else
    rmseMM = NaN;
    p95MM = NaN;
end
summary = table(angleDeg, rmseMM, p95MM, nnz(inlierMask), numel(commonIds), ...
    'VariableNames', {'rotationAngleDeg', 'rmseMM', 'p95MM', ...
    'inlierTagCount', 'commonTagCount'});
summaryCsv = fullfile(scriptDir, 'apriltag_rotation_result.csv');
writetable(summary, summaryCsv);

figureFile = fullfile(scriptDir, 'apriltag_rotation_detection.png');
renderDetections(before, after, tagFamily, figureFile);

fprintf('\nMAT result: %s\n', resultMat);
fprintf('CSV result: %s\n', summaryCsv);
fprintf('Detection image: %s\n', figureFile);

%% Local functions
function data = detectTags(imageFile, cameraParams, tagFamily, tagSizeMM, decimation, sigma)
    image = imread(imageFile);
    [ids, corners, poses, families] = readAprilTag( ...
        image, tagFamily, cameraParams, tagSizeMM, ...
        'DecimationFactor', decimation, 'GaussianSigma', sigma);

    ids = double(ids(:));
    centers = nan(numel(ids), 3);
    rotations = cell(numel(ids), 1);
    for k = 1:numel(ids)
        try
            centers(k, :) = double(poses(k).Translation(:)).';
        catch
            centers(k, :) = [NaN NaN NaN];
        end
        rotations{k} = getPoseRotation(poses(k));
    end

    data = struct('image', image, 'imageFile', imageFile, 'ids', ids, ...
        'corners', corners, 'poses', poses, 'families', families, ...
        'centers', centers, 'rotations', {rotations});
end

function [R, angleSamples, axes, valid] = comparePoseRotations(before, after, ia, ib)
    n = numel(ia);
    angleSamples = nan(n, 1);
    axes = nan(n, 3);
    valid = false(n, 1);
    for k = 1:n
        Rbefore = before.rotations{ia(k)};
        Rafter = after.rotations{ib(k)};
        if isempty(Rbefore) || isempty(Rafter)
            continue;
        end
        Rrelative = Rafter * Rbefore.';
        angleSamples(k) = rotationAngleDeg(Rrelative);
        axes(k, :) = rotationAxis(Rrelative, angleSamples(k));
        valid(k) = isfinite(angleSamples(k)) && all(isfinite(axes(k, :)));
    end
    assert(any(valid), 'No valid common-tag pose rotations.');
    validAxes = axes(valid, :);
    ref = validAxes(1, :);
    for k = 1:size(validAxes, 1)
        if dot(validAxes(k, :), ref) < 0
            validAxes(k, :) = -validAxes(k, :);
        end
    end
    axes(valid, :) = validAxes;
    candidate = find(valid, 1, 'first');
    R = after.rotations{ib(candidate)} * before.rotations{ia(candidate)}.';
end

function axis = averageAxes(axes)
    axis = mean(axes, 1);
    if norm(axis) < 1e-12
        axis = [NaN NaN NaN];
    else
        axis = axis / norm(axis);
    end
end

function R = getPoseRotation(pose)
    R = [];
    try
        if isstruct(pose) && isfield(pose, 'Rotation')
            R = double(pose.Rotation);
        elseif isprop(pose, 'Rotation')
            R = double(pose.Rotation);
        elseif isprop(pose, 'A')
            A = double(pose.A);
            R = A(1:3, 1:3);
        elseif isprop(pose, 'T')
            A = double(pose.T);
            R = A(1:3, 1:3);
        end
    catch
        R = [];
    end
    if ~isequal(size(R), [3 3]) || any(~isfinite(R(:)))
        R = [];
    end
end

function [R, t, inlierMask, residual] = fitRigidTransform(X, Y, maxResidual)
    n = size(X, 1);
    inlierMask = true(n, 1);
    R = eye(3);
    t = [0 0 0];
    residual = inf(n, 1);

    for iter = 1:4
        Xk = X(inlierMask, :);
        Yk = Y(inlierMask, :);
        cx = mean(Xk, 1);
        cy = mean(Yk, 1);
        [U, ~, V] = svd((Xk - cx).' * (Yk - cy), 'econ');
        D = eye(3);
        D(3, 3) = sign(det(U * V.'));
        R = U * D * V.';
        t = cy - cx * R;
        predicted = X * R + t;
        residual = sqrt(sum((predicted - Y).^2, 2));

        center = median(residual(inlierMask));
        spread = 1.4826 * median(abs(residual(inlierMask) - center));
        threshold = max(maxResidual, center + 3 * max(spread, 0.1));
        newMask = residual <= threshold;
        if nnz(newMask) < 3 || isequal(newMask, inlierMask)
            break;
        end
        inlierMask = newMask;
    end
end

function angle = rotationAngleDeg(R)
    c = (trace(R) - 1) / 2;
    c = min(1, max(-1, c));
    angle = acosd(c);
end

function axis = rotationAxis(R, angleDeg)
    s = sind(angleDeg);
    if abs(s) < 1e-8
        axis = [NaN NaN NaN];
        return;
    end
    axis = [R(3,2) - R(2,3), R(1,3) - R(3,1), R(2,1) - R(1,2)] ...
        / (2 * s);
    axis = axis / norm(axis);
end

function textIds = joinIds(ids)
    if isempty(ids)
        textIds = 'none';
        return;
    end
    textIds = strtrim(sprintf('%d ', ids));
end

function value = percentile(x, p)
    x = sort(x(isfinite(x)));
    if isempty(x)
        value = NaN;
        return;
    end
    index = 1 + (numel(x) - 1) * p / 100;
    lo = floor(index);
    hi = ceil(index);
    if lo == hi
        value = x(lo);
    else
        value = x(lo) + (index - lo) * (x(hi) - x(lo));
    end
end

function renderDetections(before, after, tagFamily, outputFile)
    fig = figure('Name', 'AprilTag rotation detection', ...
        'NumberTitle', 'off', 'Color', 'w', 'Visible', 'off');
    tiledlayout(fig, 1, 2, 'Padding', 'compact', 'TileSpacing', 'compact');
    drawDetection(nexttile, before, tagFamily, 'Before (1.png)');
    drawDetection(nexttile, after, tagFamily, 'After (2.png)');
    exportgraphics(fig, outputFile, 'Resolution', 150);
    close(fig);
end

function drawDetection(ax, data, tagFamily, titleText)
    imshow(data.image, 'Parent', ax);
    hold(ax, 'on');
    for k = 1:numel(data.ids)
        c = getCorners(data.corners, k);
        c = [c; c(1,:)];
        center = mean(c(1:4,:), 1);
        plot(ax, c(:,1), c(:,2), 'g-', 'LineWidth', 1.5);
        plot(ax, center(1), center(2), 'r+', 'MarkerSize', 8, 'LineWidth', 1.2);
        text(ax, center(1) + 6, center(2), sprintf('ID %d', data.ids(k)), ...
            'Color', 'y', 'FontSize', 10, 'FontWeight', 'bold', ...
            'Clipping', 'on');
    end
    title(ax, sprintf('%s: %s, %d tags', titleText, tagFamily, numel(data.ids)));
    hold(ax, 'off');
end

function corners = getCorners(allCorners, index)
    if ismatrix(allCorners)
        corners = allCorners;
    else
        corners = squeeze(allCorners(:,:,index));
    end
    assert(isequal(size(corners), [4 2]), 'Unexpected AprilTag corner size.');
end
