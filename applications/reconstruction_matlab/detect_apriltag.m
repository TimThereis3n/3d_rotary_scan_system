%% detect_apriltag.m
% 批量检测 rotary_scan 下每个采集组的白场图 white.bmp。
% AprilTag 只从白场图检测，避免误读 GC/PS 等结构光图案。

clc;
scriptDir = fileparts(mfilename('fullpath'));

%% ==================== 可调整参数 ====================
inputRoot = fullfile(scriptDir, '..', 'image_saved', 'rotary_scan');
cameraFile = fullfile(scriptDir, 'cameraParams.mat');
preferredImageName = 'white.bmp';
% AprilTag 检测预处理；只作用于标签识别，不修改原始采集图。
tagEnhanceContrast = false;
tagSharpenRadius = 1.0;
tagSharpenAmount = 1.0;

tagFamily = 'tag36h11';
expectedTagIds = 0:15;
tagSizeMM = 15;              % 标签黑色编码区域的实际边长，单位 mm
decimationFactor = 1;        % 1 保留最大检测距离和角点精度
gaussianSigma = 0;

batchDataFile = fullfile(inputRoot, 'apriltag_batch_results.mat');
batchCsvFile = fullfile(inputRoot, 'apriltag_batch_summary.csv');

assert(isfolder(inputRoot), '找不到旋转采集目录：%s', inputRoot);
assert(isfile(cameraFile), '找不到相机标定文件：%s', cameraFile);

cameraData = load(cameraFile, 'cameraParams');
assert(isfield(cameraData, 'cameraParams'), ...
    'cameraParams.mat 中缺少 cameraParams 变量。');
cameraParams = cameraData.cameraParams;

groupDirs = dir(fullfile(inputRoot, 'group_*'));
groupDirs = groupDirs([groupDirs.isdir]);
assert(~isempty(groupDirs), '目录中没有找到 group_* 采集组：%s', inputRoot);

[~, sortOrder] = sort({groupDirs.name});
groupDirs = groupDirs(sortOrder);

fprintf('输入目录：%s\n', inputRoot);
fprintf('检测族：%s，标签尺寸：%.3f mm\n', tagFamily, tagSizeMM);
fprintf('发现采集组：%d\n\n', numel(groupDirs));

results = repmat(struct( ...
    'groupName', '', ...
    'imageFile', '', ...
    'panAngle', NaN, ...
    'numTags', 0, ...
    'ids', [], ...
    'corners', [], ...
    'poses', [], ...
    'detectedFamilies', [], ...
    'tagSummary', []), 0, 1);

for groupIndex = 1:numel(groupDirs)
    groupName = groupDirs(groupIndex).name;
    groupPath = fullfile(inputRoot, groupName);
    imageFile = findGroupImage(groupPath, preferredImageName);

    fprintf('[%d/%d] %s\n', groupIndex, numel(groupDirs), groupName);
    if isempty(imageFile)
        fprintf('  未找到 %s，跳过该组（不会回退到其它 BMP）。\n\n', ...
            preferredImageName);
        continue;
    end

    image = imread(imageFile);
    image = enhanceTagImage(image, tagEnhanceContrast, ...
        tagSharpenRadius, tagSharpenAmount);
    [ids, corners, poses, detectedFamilies] = readAprilTag( ...
        image, tagFamily, cameraParams, tagSizeMM, ...
        'DecimationFactor', decimationFactor, ...
        'GaussianSigma', gaussianSigma);

    numTags = numel(ids);
    detectedIds = double(ids(:)).';
    tagSummary = buildTagSummary(ids, corners, poses);
    panAngle = parsePanAngle(groupName);

    fprintf('  图像：%s\n', imageFile);
    fprintf('  检测到标签数：%d\n', numTags);
    if isempty(detectedIds)
        fprintf('  未检测到 AprilTag。\n');
    else
        fprintf('  检测到的 ID：');
        fprintf('%d ', detectedIds);
        fprintf('\n');

        if ~isempty(expectedTagIds)
            unexpectedIds = setdiff(detectedIds, expectedTagIds);
            missingIds = setdiff(expectedTagIds, detectedIds);
            if ~isempty(unexpectedIds)
                fprintf('  警告：未配置的 ID：');
                fprintf('%d ', unexpectedIds);
                fprintf('\n');
            end
            if ~isempty(missingIds)
                fprintf('  缺失的配置 ID：');
                fprintf('%d ', missingIds);
                fprintf('\n');
            end
        end
    end

    outputImageFile = fullfile(groupPath, 'apriltag_detection.png');
    renderDetection(image, ids, corners, poses, tagFamily, outputImageFile);

    outputDataFile = fullfile(groupPath, 'apriltag_detection.mat');
    save(outputDataFile, 'imageFile', 'groupName', 'panAngle', ...
        'tagFamily', 'expectedTagIds', 'tagSizeMM', 'ids', 'corners', ...
        'poses', 'detectedFamilies', 'tagSummary', '-v7.3');

    result = struct( ...
        'groupName', groupName, ...
        'imageFile', imageFile, ...
        'panAngle', panAngle, ...
        'numTags', numTags, ...
        'ids', detectedIds, ...
        'corners', corners, ...
        'poses', poses, ...
        'detectedFamilies', detectedFamilies, ...
        'tagSummary', tagSummary);
    results(end + 1, 1) = result; %#ok<SAGROW>

    fprintf('  检测图：%s\n', outputImageFile);
    fprintf('  结果：%s\n\n', outputDataFile);
end

if isempty(results)
    error('没有任何采集组成功完成 AprilTag 检测。');
end

summaryTable = table( ...
    {results.groupName}.', ...
    {results.imageFile}.', ...
    [results.panAngle].', ...
    [results.numTags].', ...
    'VariableNames', {'groupName', 'imageFile', 'panAngle', 'numTags'});

save(batchDataFile, 'inputRoot', 'cameraFile', 'preferredImageName', ...
    'tagFamily', 'expectedTagIds', 'tagSizeMM', 'results', 'summaryTable', ...
    '-v7.3');
writetable(summaryTable, batchCsvFile);

fprintf('================ 批量检测完成 ================\n');
fprintf('成功处理组数：%d/%d\n', height(summaryTable), numel(groupDirs));
fprintf('汇总 MAT：%s\n', batchDataFile);
fprintf('汇总 CSV：%s\n', batchCsvFile);

%% ==================== 局部函数 ====================
function imageFile = findGroupImage(groupPath, preferredImageName)
    preferredFile = fullfile(groupPath, preferredImageName);
    if isfile(preferredFile)
        imageFile = preferredFile;
        return;
    end

    % 不回退到其它 BMP：结构光图案可能被误当作 AprilTag 输入。
    imageFile = '';
end

function image = enhanceTagImage(image, enableContrast, sharpenRadius, sharpenAmount)
    % 仅用于 AprilTag 检测，避免改变相位解码使用的原始白场图。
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

function panAngle = parsePanAngle(groupName)
    token = regexp(groupName, 'pan_(-?\d+)', 'tokens', 'once');
    if isempty(token)
        panAngle = NaN;
    else
        panAngle = str2double(token{1});
    end
end

function tagSummary = buildTagSummary(ids, corners, poses)
    numTags = numel(ids);
    tagSummary = nan(numTags, 5);  % [ID, 平均边长像素, Tx, Ty, Tz]

    for k = 1:numTags
        tagCorners = getTagCorners(corners, k);
        closedCorners = [tagCorners; tagCorners(1, :)];
        edgeLengths = sqrt(sum(diff(closedCorners, 1, 1).^2, 2));

        translation = [NaN, NaN, NaN];
        if numel(poses) >= k
            translation = double(poses(k).Translation(:)).';
        end
        tagSummary(k, :) = [double(ids(k)), mean(edgeLengths), translation];
    end
end

function renderDetection(image, ids, corners, poses, tagFamily, outputImageFile)
    numTags = numel(ids);
    fig = figure('Name', 'AprilTag 检测结果', ...
        'NumberTitle', 'off', 'Color', 'w', 'Visible', 'off');
    imshow(image);
    hold on;

    for k = 1:numTags
        tagCorners = getTagCorners(corners, k);
        tagCenter = mean(tagCorners, 1);
        closedCorners = [tagCorners; tagCorners(1, :)];

        plot(closedCorners(:, 1), closedCorners(:, 2), 'g-', ...
            'LineWidth', 2);
        plot(tagCorners(:, 1), tagCorners(:, 2), 'ro', ...
            'MarkerSize', 6, 'LineWidth', 1.2, 'MarkerFaceColor', 'r');
        plot(tagCenter(1), tagCenter(2), 'b+', ...
            'MarkerSize', 10, 'LineWidth', 1.5);

        edgeLengths = sqrt(sum(diff(closedCorners, 1, 1).^2, 2));
        label = sprintf('ID %d\n%.1f px', double(ids(k)), mean(edgeLengths));
        if numel(poses) >= k
            translation = double(poses(k).Translation(:));
            if numel(translation) >= 3 && isfinite(translation(3))
                label = sprintf('%s\nZ=%.1f mm', label, translation(3));
            end
        end
        text(tagCenter(1) + 8, tagCenter(2), label, ...
            'Color', 'y', 'FontSize', 11, 'FontWeight', 'bold', ...
            'Interpreter', 'none', 'Clipping', 'on');
    end

    title(sprintf('%s：检测到 %d 个标签', tagFamily, numTags));
    hold off;
    drawnow;
    exportgraphics(fig, outputImageFile, 'Resolution', 150);
    close(fig);
end

function tagCorners = getTagCorners(allCorners, index)
    % readAprilTag 返回每个标签 4×2 的四角点；单标签时可能省略第三维。
    if ismatrix(allCorners)
        tagCorners = allCorners;
    else
        tagCorners = squeeze(allCorners(:, :, index));
    end
    assert(isequal(size(tagCorners), [4, 2]), ...
        'AprilTag 角点数据尺寸异常。');
end
