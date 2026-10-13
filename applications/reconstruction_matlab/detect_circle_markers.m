%% detect_circle_markers.m
clear; clc;

%% ====================== 用户配置 ======================
runBatch = false;  % true=批量识别，false=只识别 singleImage

inputDir = fullfile(fileparts(mfilename('fullpath')), '..', 'image_saved', 'rotary_scan');

singleImage = fullfile(inputDir, '1.bmp');

outputDir = fullfile(fileparts(mfilename('fullpath')), 'circle_marker_results');

% 圆点半径范围（像素）。不知道时先用 [8 40]，再按结果调整。
radiusRange = [5 50];
sensitivity = 0.92;
edgeThreshold = 0.10;
minCircularity = 0.45;
blobSensitivity = 0.68;              % 亮斑自适应阈值，越大越容易检出弱点
% 旋转台在图像中近似为椭圆。下面参数用于排除光学平台螺纹孔。
useRingConstraint = true;
ringCenterXY = [2050, 2250];       % 椭圆中心 [x,y]，按检测图调整
ringAxesXY = [1500, 470];          % 椭圆长短半轴 [x半轴,y半轴]
ringTolerance = 0.35;              % 环带宽度；越小越严格
maxMarkerCount = 999;               % 你的标记点数量上限
saveOverlay = true;
showFigure = true;                 % 是否在MATLAB窗口显示检测结果图
showScores = false;                % 是否在图上显示检测分数（false时文字更清晰）
labelOffsetPixels = 28;            % 编号向椭圆外侧偏移的像素数

if runBatch
    inputSpec = fullfile(inputDir, 'group_*', 'white.bmp');
else
    inputSpec = singleImage;
end

options = struct('RadiusRange', radiusRange, 'Sensitivity', sensitivity, ...
    'EdgeThreshold', edgeThreshold, 'ObjectPolarity', 'bright', ...
    'MinCircularity', minCircularity, 'OutputDir', outputDir, ...
    'BlobSensitivity', blobSensitivity, ...
    'SaveOverlay', saveOverlay, 'Display', showFigure, ...
    'UseRingConstraint', useRingConstraint, 'RingCenterXY', ringCenterXY, ...
    'RingAxesXY', ringAxesXY, 'RingTolerance', ringTolerance, ...
    'MaxMarkerCount', maxMarkerCount, 'ShowScores', showScores, ...
    'LabelOffsetPixels', labelOffsetPixels);
results = detect_circle_markers_core(inputSpec, options);
save(fullfile(outputDir, 'circle_marker_results.mat'), 'results', 'options', '-v7.3');
fprintf('完成。结果已保存到：%s\n', outputDir);

function results = detect_circle_markers_core(inputSpec, opt)
files = resolve_image_files(inputSpec);
assert(~isempty(files), '未找到输入图片。');
if ~exist(opt.OutputDir, 'dir'), mkdir(opt.OutputDir); end

results = repmat(empty_result(), numel(files), 1);
for k = 1:numel(files)
    results(k) = detect_one(files{k}, opt);
    fprintf('[%d/%d] %s: %d 个圆点\n', k, numel(files), files{k}, ...
        size(results(k).centers, 1));
end
end

function result = detect_one(fileName, opt)
image = imread(fileName);
gray = to_detection_image(image);

% 透视下的白色圆点会变成椭圆亮斑，因此在启用平台环约束时优先使用
% 亮斑连通域检测；只有连通域没有结果时才回退到圆检测。
if opt.UseRingConstraint
    [centers, radii, scores] = detect_bright_blobs(gray, opt.RadiusRange, ...
        opt.BlobSensitivity);
else
    [centers, radii, scores] = imfindcircles(gray, opt.RadiusRange, ...
        'ObjectPolarity', char(opt.ObjectPolarity), ...
        'Sensitivity', opt.Sensitivity, 'EdgeThreshold', opt.EdgeThreshold, ...
        'Method', 'TwoStage');
end

% A second pass is useful for dark rings when the white center is clipped.
if isempty(centers) && strcmpi(string(opt.ObjectPolarity), 'bright')
    [centers, radii, scores] = imfindcircles(gray, opt.RadiusRange, ...
        'ObjectPolarity', 'dark', 'Sensitivity', opt.Sensitivity, ...
        'EdgeThreshold', opt.EdgeThreshold, 'Method', 'TwoStage');
end

% 连通域方法已经按面积、偏心率和实心度筛选；透视椭圆不再使用
% 原来的圆形对比度筛选，否则会误删顶部的细长标记。
if opt.UseRingConstraint
    keep = true(size(radii));
else
    keep = true(size(radii));
    for i = 1:numel(radii)
        keep(i) = marker_circularity(gray, centers(i,:), radii(i)) >= opt.MinCircularity;
    end
end
centers = centers(keep,:); radii = radii(keep); scores = scores(keep);

% 真正的标记点应位于旋转台外缘的透视椭圆附近；背景螺纹孔通常不满足此条件。
if opt.UseRingConstraint && ~isempty(centers)
    normalized = (centers - opt.RingCenterXY) ./ opt.RingAxesXY;
    ellipseRadius = sqrt(sum(normalized.^2, 2));
    keep = abs(ellipseRadius - 1) <= opt.RingTolerance;
    centers = centers(keep,:); radii = radii(keep); scores = scores(keep);
end

% 如果仍有少量候选超出数量上限，保留检测分数最高的候选。
if opt.MaxMarkerCount > 0 && numel(scores) > opt.MaxMarkerCount
    [~, scoreOrder] = sort(scores, 'descend');
    best = scoreOrder(1:opt.MaxMarkerCount);
    centers = centers(best,:); radii = radii(best); scores = scores(best);
end

% Stable ordering: image row first, then column. This is not an ID; it makes
% results reproducible and leaves correspondence to the caller's geometry step.
if ~isempty(centers)
    [~, order] = sortrows([centers(:,2), centers(:,1)], [1 2]);
    centers = centers(order,:); radii = radii(order); scores = scores(order);
end

overlayFile = '';
if strlength(string(opt.OutputDir)) > 0 && opt.SaveOverlay
    [~, stem] = fileparts(fileName);
    overlayFile = fullfile(opt.OutputDir, [stem, '_circle_detection.png']);
    render_overlay(image, centers, radii, scores, overlayFile, fileName, opt);
end
if opt.Display
    render_overlay(image, centers, radii, scores, '', fileName, opt);
end

result = empty_result();
result.imageFile = fileName;
result.centers = centers;
result.radii = radii;
result.scores = scores;
result.annotatedImageFile = overlayFile;
result.radiusRange = opt.RadiusRange;
end

function image = to_detection_image(raw)
if ndims(raw) == 3
    raw = rgb2gray(raw);
end
image = im2single(raw);
image = medfilt2(image, [3 3], 'symmetric');
limits = stretchlim(image, [0.01 0.995]);
if limits(1) < limits(2)
    image = imadjust(image, limits, [0 1]);
end
end

function [centers, radii, scores] = detect_bright_blobs(image, radiusRange, blobSensitivity)
% 检测白色圆点/椭圆点的亮区域，不要求其在透视下保持圆形。
binary = imbinarize(image, 'adaptive', 'ForegroundPolarity', 'bright', ...
    'Sensitivity', blobSensitivity);
binary = bwareaopen(binary, max(4, round(pi * radiusRange(1)^2 * 0.20)));
props = regionprops(binary, image, ...
    'Area', 'Centroid', 'EquivDiameter', 'Eccentricity', ...
    'Solidity', 'MeanIntensity');

centers = zeros(0,2); radii = zeros(0,1); scores = zeros(0,1);
for k = 1:numel(props)
    radius = props(k).EquivDiameter / 2;
    if radius < radiusRange(1) || radius > radiusRange(2)
        continue;
    end
    if props(k).Eccentricity > 0.99 || props(k).Solidity < 0.45
        continue;
    end
    centers(end+1,:) = props(k).Centroid; %#ok<AGROW>
    radii(end+1,1) = radius; %#ok<AGROW>
    scores(end+1,1) = props(k).MeanIntensity * props(k).Solidity; %#ok<AGROW>
end
end

function c = marker_circularity(image, center, radius)
% Reject elongated edges and large background structures.
[h,w] = size(image);
x = round(center(1)); y = round(center(2)); r = max(2, round(radius));
x1 = max(1, x-r); x2 = min(w, x+r); y1 = max(1, y-r); y2 = min(h, y+r);
patch = image(y1:y2, x1:x2);
if isempty(patch), c = 0; return; end
[xx,yy] = meshgrid(1:size(patch,2), 1:size(patch,1));
cx = x-x1+1; cy = y-y1+1;
ring = (xx-cx).^2 + (yy-cy).^2 <= (0.75*r)^2;
inner = (xx-cx).^2 + (yy-cy).^2 <= (0.45*r)^2;
outer = (xx-cx).^2 + (yy-cy).^2 <= (1.15*r)^2;
if nnz(inner) < 3 || nnz(outer) <= nnz(inner), c = 0; return; end
inside = mean(patch(inner)); annulus = mean(patch(outer & ~ring));
c = abs(inside-annulus) / max(std(patch(:)) + eps, 0.05);
c = min(1, c);
end

function render_overlay(raw, centers, radii, scores, outputFile, titleText, opt)
fig = figure('Visible', 'off', 'Color', 'w');
imshow(raw); hold on;
for i = 1:size(centers,1)
    viscircles(centers(i,:), radii(i), 'Color', 'g', 'LineWidth', 0.8);
    direction = centers(i,:) - opt.RingCenterXY;
    direction = direction ./ max(norm(direction), eps);
    labelPosition = centers(i,:) + opt.LabelOffsetPixels * direction;
    if opt.ShowScores
        label = sprintf('%d (%.2f)', i, scores(i));
    else
        label = sprintf('%d', i);
    end
    text(labelPosition(1), labelPosition(2), label, ...
        'Color', 'y', 'FontSize', 9, 'FontWeight', 'bold', 'Clipping', 'on');
end
title(sprintf('%s: %d circular markers', titleText, size(centers,1)), ...
    'Interpreter', 'none');
if strlength(string(outputFile)) > 0
    exportgraphics(fig, outputFile, 'Resolution', 150);
end
if strlength(string(outputFile)) == 0
    set(fig, 'Visible', 'on');
    drawnow;
end
close_if_saved(fig, outputFile);
end

function close_if_saved(fig, outputFile)
if strlength(string(outputFile)) > 0
    close(fig);
end
end

function files = resolve_image_files(inputSpec)
if isstring(inputSpec) && isscalar(inputSpec), inputSpec = char(inputSpec); end
if iscell(inputSpec)
    files = cellfun(@char, inputSpec, 'UniformOutput', false); return;
end
if isfolder(inputSpec)
    entries = dir(fullfile(inputSpec, '*.bmp'));
    entries = [entries; dir(fullfile(inputSpec, '*.png')); dir(fullfile(inputSpec, '*.jpg'))];
    files = fullfile({entries.folder}, {entries.name});
elseif contains(inputSpec, '*') || contains(inputSpec, '?')
    entries = dir(inputSpec); files = fullfile({entries.folder}, {entries.name});
else
    assert(isfile(inputSpec), 'Image file not found: %s', inputSpec);
    files = {inputSpec};
end
files = files(:);
end

function n = min_image_dimension(fileName)
info = imfinfo(fileName); n = min(info.Width, info.Height);
end

function result = empty_result()
result = struct('imageFile', '', 'centers', zeros(0,2), 'radii', zeros(0,1), ...
    'scores', zeros(0,1), 'annotatedImageFile', '', 'radiusRange', [NaN NaN]);
end
