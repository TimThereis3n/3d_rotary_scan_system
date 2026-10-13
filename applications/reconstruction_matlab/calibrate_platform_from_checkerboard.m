%% calibrate_platform_from_checkerboard.m
% 假设：棋盘格中心就是平台原点，棋盘格平面就是平台Z=0平面。
% 输出平台坐标系与相机坐标系之间的外参。

clc;
scriptDir = fileparts(mfilename('fullpath'));
imageFile = fullfile(scriptDir, '..', 'image_saved', 'cam_calib', '1.bmp');
cameraFile = fullfile(scriptDir, 'cameraParams.mat');
outputFile = fullfile(scriptDir, 'platform_extrinsics.mat');
checkImageFile = fullfile(scriptDir, 'platform_extrinsics_check.png');
cornerDetectionImageFile = fullfile(scriptDir, 'platform_corner_detection.png');

checkerboardInnerCorners = [9, 7];  % 内角点数，允许行列顺序互换
% MATLAB 的 detectCheckerboardPoints 返回的是方格数，
% 因此 9×7 个内角点对应 10×8 个方格。
expectedBoardSizes = checkerboardInnerCorners + 1;
expectedBoardSizes = [expectedBoardSizes; fliplr(expectedBoardSizes)];
squareSizeMM = 12;
checkerboardROI = [500, 1700, 3300, 1300];  % [x y width height]
showCornerDetection = false;  % 显示并保存角点检测结果

assert(isfile(imageFile), '找不到棋盘格图像：%s', imageFile);
assert(isfile(cameraFile), '找不到相机标定文件：%s', cameraFile);

cameraData = load(cameraFile, 'cameraParams');
cameraParams = cameraData.cameraParams;
image = imread(imageFile);

% 先在棋盘格附近检测，避免大面积黑色背景干扰。
roiX0 = max(1, checkerboardROI(1));
roiY0 = max(1, checkerboardROI(2));
roiX1 = min(size(image, 2), roiX0 + checkerboardROI(3) - 1);
roiY1 = min(size(image, 1), roiY0 + checkerboardROI(4) - 1);
roiImage = image(roiY0:roiY1, roiX0:roiX1, :);
try
    [roiPoints, detectedBoardSize] = detectCheckerboardPoints( ...
        roiImage, 'PartialDetections', true);
catch
    [roiPoints, detectedBoardSize] = detectCheckerboardPoints(roiImage);
end
imagePoints = roiPoints + [roiX0 - 1, roiY0 - 1];
assert(~isempty(imagePoints), '未检测到棋盘格角点。');
detectedInnerCorners = detectedBoardSize - 1;
displayInnerCorners = sort(detectedInnerCorners, 'descend');
fprintf('检测到棋盘格方格数：[%d %d]，对应内角点：[%d %d]，共 %d 个\n', ...
    detectedBoardSize(1), detectedBoardSize(2), ...
    displayInnerCorners(1), displayInnerCorners(2), size(imagePoints, 1));
assert(any(all(expectedBoardSizes == detectedBoardSize, 2)), ...
    ['检测到的方格尺寸[%d %d]与10×8方格预期不一致。' ...
     '请检查棋盘格照片是否完整清晰。'], ...
    detectedBoardSize(1), detectedBoardSize(2));

% 显示检测结果，便于确认角点顺序、覆盖范围和是否存在误检。
assert(all(isfinite(imagePoints(:))), '检测到的棋盘格角点包含无效坐标。');
if showCornerDetection
    cornerFig = figure('Name', '棋盘格角点检测结果', ...
        'NumberTitle', 'off', 'Color', 'w');
    imshow(image);
    hold on;
    plot(imagePoints(:, 1), imagePoints(:, 2), 'ro', ...
        'MarkerSize', 7, 'LineWidth', 1.5, 'MarkerFaceColor', 'r');

    for k = 1:size(imagePoints, 1)
        text(imagePoints(k, 1) + 8, imagePoints(k, 2), sprintf('%d', k), ...
            'Color', 'y', 'FontSize', 10, 'FontWeight', 'bold', ...
            'Clipping', 'on');
    end

    title(sprintf('检测角点：内角点 [%d %d]，共 %d 个（方格 [%d %d]）', ...
        displayInnerCorners(1), displayInnerCorners(2), size(imagePoints, 1), ...
        detectedBoardSize(1), detectedBoardSize(2)));
    hold off;
    drawnow;
    exportgraphics(cornerFig, cornerDetectionImageFile, 'Resolution', 150);
    fprintf('角点检测图已保存：%s\n', cornerDetectionImageFile);
end

% 对称棋盘格的内角点均值就是整张棋盘格的几何中心。
boardXY = generateCheckerboardPoints(detectedBoardSize, squareSizeMM);
assert(size(boardXY, 1) == size(imagePoints, 1), ...
    ['生成的世界角点数为%d，但图像角点数为%d。' ...
     '请检查棋盘格尺寸和角点检测结果。'], ...
    size(boardXY, 1), size(imagePoints, 1));
boardXY = boardXY - mean(boardXY, 1);
% extrinsics 的棋盘格世界点必须是平面 N×2 坐标，第三维由平面模型隐含为 Z=0。
worldPoints = boardXY;
worldPoints3D = [worldPoints, zeros(size(worldPoints, 1), 1)];

% MATLAB外参约定：cameraPoint = platformPoint * R + t。
[R_platform_to_camera, t_platform_to_camera] = ...
    extrinsics(imagePoints, worldPoints, cameraParams);

R_camera_to_platform = R_platform_to_camera';
t_camera_to_platform = -t_platform_to_camera * R_camera_to_platform;

reprojectedPoints = worldToImage( ...
    cameraParams, R_platform_to_camera, t_platform_to_camera, worldPoints3D);
reprojectionError = reprojectedPoints - imagePoints;
reprojectionRMSE = sqrt(mean(sum(reprojectionError.^2, 2)));
reprojectionP95 = prctile(sqrt(sum(reprojectionError.^2, 2)), 95);

fprintf('平台棋盘格重投影RMSE：%.4f pixel\n', reprojectionRMSE);
fprintf('平台棋盘格重投影P95：%.4f pixel\n', reprojectionP95);
fprintf('平台到相机 R：\n');
disp(R_platform_to_camera);
fprintf('平台到相机 t [mm]：\n');
disp(t_platform_to_camera);
fprintf('相机到平台 t [mm]：\n');
disp(t_camera_to_platform);

% 相机中心在平台坐标系中的位置。
cameraCenterPlatform = t_camera_to_platform;
fprintf('相机中心在平台坐标系中的位置 [mm]：[%g %g %g]\n', ...
    cameraCenterPlatform(1), cameraCenterPlatform(2), cameraCenterPlatform(3));

save(outputFile, ...
    'R_platform_to_camera', 't_platform_to_camera', ...
    'R_camera_to_platform', 't_camera_to_platform', ...
    'worldPoints', 'worldPoints3D', 'imagePoints', 'reprojectedPoints', ...
    'reprojectionRMSE', 'reprojectionP95', ...
    'checkerboardInnerCorners', 'expectedBoardSizes', ...
    'detectedBoardSize', 'detectedInnerCorners', 'squareSizeMM', ...
    'cameraCenterPlatform');

% 保存重投影叠加图。
fig = figure('Visible', 'off', 'Color', 'w');
imshow(image);
hold on;
plot(imagePoints(:,1), imagePoints(:,2), 'ro', 'MarkerSize', 5, 'LineWidth', 1);
plot(reprojectedPoints(:,1), reprojectedPoints(:,2), 'g+', 'MarkerSize', 6, 'LineWidth', 1);
legend('检测角点', '重投影角点', 'Location', 'best');
title(sprintf('平台外参重投影 RMSE = %.3f pixel', reprojectionRMSE));
exportgraphics(fig, checkImageFile, 'Resolution', 150);
close(fig);

fprintf('外参已保存：%s\n', outputFile);
fprintf('检查图已保存：%s\n', checkImageFile);
