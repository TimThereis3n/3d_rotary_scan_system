clc;
clear;

%% 在实物图像上绘制深度标定有效区域的外接框
scriptDir = fileparts(mfilename('fullpath'));
calibrationFile = fullfile(scriptDir, 'depth_results', ...
    'depth_calibration.mat');
objectImageFile = fullfile(scriptDir, '..', 'image_saved', ...
    'object', '1.png');
outputFile = fullfile(scriptDir, '..', 'image_saved', ...
    'object', '1_valid_region.png');

assert(isfile(calibrationFile), ...
    '找不到深度标定文件：%s', calibrationFile);
assert(isfile(objectImageFile), ...
    '找不到实物图像：%s', objectImageFile);

calibration = matfile(calibrationFile);
variableNames = who(calibration);
assert(ismember('valid_mask', variableNames), ...
    '深度标定文件中不存在valid_mask：%s', calibrationFile);

validMask = logical(calibration.valid_mask);
objectImage = imread(objectImageFile);
assert(size(objectImage, 1) == size(validMask, 1) && ...
    size(objectImage, 2) == size(validMask, 2), ...
    ['实物图像尺寸[%d %d]与标定掩膜尺寸[%d %d]不一致。' ...
     '不能通过缩放掩膜来画框，否则像素坐标会失真。'], ...
    size(objectImage, 1), size(objectImage, 2), ...
    size(validMask, 1), size(validMask, 2));

% 只取最大连通区域，防止少量孤立有效像素扩大外接框。
components = bwconncomp(validMask, 8);
assert(components.NumObjects > 0, ...
    'valid_mask中没有有效像素，请先完成深度-相位标定。');

componentSizes = cellfun(@numel, components.PixelIdxList);
[mainArea, mainIndex] = max(componentSizes);
[rows, columns] = ind2sub(size(validMask), ...
    components.PixelIdxList{mainIndex});

xMin = min(columns);
xMax = max(columns);
yMin = min(rows);
yMax = max(rows);
boundingBox = [xMin, yMin, xMax-xMin, yMax-yMin];

lineWidth = max(3, round(min(size(validMask))/300));
markedImage = insertShape(objectImage, 'Rectangle', boundingBox, ...
    'Color', 'red', 'LineWidth', lineWidth);
imwrite(markedImage, outputFile);

fprintf('标定有效像素总数：%d\n', nnz(validMask));
fprintf('最大连通区域像素数：%d\n', mainArea);
fprintf('有效区域外接框：[x=%d, y=%d, width=%d, height=%d]\n', ...
    xMin, yMin, xMax-xMin, yMax-yMin);
fprintf('结果已保存：%s\n', outputFile);

figure('Name', '深度标定有效区域', 'Color', 'w');
imshow(markedImage);
title(sprintf('深度标定有效区域：x=%d..%d，y=%d..%d', ...
    xMin, xMax, yMin, yMax));

