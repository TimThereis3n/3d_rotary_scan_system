%% DETECT_PHASE_TO_DEPTH_CORNERS
% Batch-run checkerboard corner detection for every Z*/18.bmp.
%
% The detector runs on each complete image. No ROI, crop, image resize, or
% coordinate offset is applied. Results are written for later calibration
% inspection:
%   checkerboard_corner_results/corner_summary.csv
%   checkerboard_corner_results/all_corners.csv
%   checkerboard_corner_results/<group>_corners.mat
%   checkerboard_corner_results/<group>_corners.csv
%   checkerboard_corner_results/<group>_overlay.png
%
% Run by pressing Run or typing the file name in MATLAB.
clc;
scriptDir = fileparts(mfilename('fullpath'));
inputRoot = fullfile(scriptDir, '../image_saved/phase_to_depth');
outputDir = fullfile(inputRoot, 'checkerboard_corner_results');

squareSizeMM = 15;

assert(isfolder(inputRoot), '输入目录不存在：%s', inputRoot);
if ~exist(outputDir, 'dir'), mkdir(outputDir); end

folders = dir(fullfile(inputRoot, 'Z*'));
folders = folders([folders.isdir]);
groupNumber = nan(numel(folders), 1);
for i = 1:numel(folders)
    token = regexp(folders(i).name, '^Z(\d+)$', 'tokens', 'once');
    if ~isempty(token), groupNumber(i) = str2double(token{1}); end
end
folders = folders(isfinite(groupNumber));
groupNumber = groupNumber(isfinite(groupNumber));
[groupNumber, order] = sort(groupNumber);
folders = folders(order);
assert(~isempty(folders), '输入目录下没有找到Z*子目录：%s', inputRoot);

results = repmat(struct( ...
    'group', '', 'imageFile', '', 'detected', false, ...
    'boardSizeSquares', [NaN NaN], 'cornerCount', 0, ...
    'squareSizeMM', squareSizeMM, ...
    'imageHeight', 0, 'imageWidth', 0, ...
    'meanHorizontalSpacingPx', NaN, 'meanVerticalSpacingPx', NaN, ...
    'minIntensity', NaN, 'maxIntensity', NaN, ...
    'saturatedPixelRatio', NaN, 'message', ''), numel(folders), 1);

allGroup = strings(0, 1);
allIndex = zeros(0, 1);
allRow = zeros(0, 1);
allCol = zeros(0, 1);
allX = zeros(0, 1);
allY = zeros(0, 1);

for i = 1:numel(folders)
    group = folders(i).name;
    imageFile = fullfile(folders(i).folder, group, '18.bmp');
    results(i).group = group;
    results(i).imageFile = imageFile;
    fprintf('[%d/%d] %s\n', i, numel(folders), group);

    if ~isfile(imageFile)
        results(i).message = '18.bmp不存在';
        fprintf('  跳过：%s\n', results(i).message);
        continue;
    end

    image = imread(imageFile);
    if ndims(image) == 3, image = rgb2gray(image); end
    imageDouble = double(image);
    [H, W] = size(imageDouble);
    results(i).imageHeight = H;
    results(i).imageWidth = W;
    results(i).minIntensity = min(imageDouble(:));
    results(i).maxIntensity = max(imageDouble(:));
    results(i).saturatedPixelRatio = nnz(imageDouble >= 245) / numel(imageDouble);

    try
        % Full-frame detection: intentionally no ROI or crop.
        [imagePoints, boardSize] = detectCheckerboardPoints(image);
        detected = ~isempty(imagePoints) && all(isfinite(imagePoints(:)));
    catch exception
        imagePoints = zeros(0, 2);
        boardSize = [NaN NaN];
        detected = false;
        results(i).message = exception.message;
    end

    gridConsistent = false;
    if detected
        cornerRows = boardSize(1) - 1;
        cornerCols = boardSize(2) - 1;
        gridConsistent = isfinite(cornerRows) && isfinite(cornerCols) && ...
            cornerRows > 0 && cornerCols > 0 && ...
            size(imagePoints, 1) == cornerRows * cornerCols;
    end

    results(i).detected = detected;
    if detected
        results(i).boardSizeSquares = boardSize;
        results(i).cornerCount = size(imagePoints, 1);
        results(i).message = 'OK';

        pointCount = size(imagePoints, 1);
        if gridConsistent
            pointGrid = reshape(imagePoints, [cornerCols, cornerRows, 2]);
            dx = diff(pointGrid, 1, 1);
            dy = diff(pointGrid, 1, 2);
            results(i).meanHorizontalSpacingPx = mean(vecnorm(dx, 2, 3), 'all');
            results(i).meanVerticalSpacingPx = mean(vecnorm(dy, 2, 3), 'all');
            [row, col] = ndgrid(1:cornerRows, 1:cornerCols);
            row = row(:);
            col = col(:);
        else
            % Preserve every detected point even if the detector's boardSize
            % metadata is inconsistent; do not reject it by point count.
            row = nan(pointCount, 1);
            col = nan(pointCount, 1);
        end
        allGroup = [allGroup; repmat(string(group), pointCount, 1)]; %#ok<AGROW>
        allIndex = [allIndex; (1:pointCount)']; %#ok<AGROW>
        allRow = [allRow; row]; %#ok<AGROW>
        allCol = [allCol; col]; %#ok<AGROW>
        allX = [allX; imagePoints(:, 1)]; %#ok<AGROW>
        allY = [allY; imagePoints(:, 2)]; %#ok<AGROW>

        pointTable = table((1:pointCount)', row, col, ...
            imagePoints(:, 1), imagePoints(:, 2), ...
            'VariableNames', {'CornerIndex', 'RowIndex', 'ColumnIndex', 'X_px', 'Y_px'});
        groupName = string(group);
        writetable(pointTable, fullfile(outputDir, groupName + "_corners.csv"));
        save(fullfile(outputDir, groupName + "_corners.mat"), ...
            'imagePoints', 'boardSize', 'pointTable', 'imageFile');
    else
        fprintf('  未识别：%s\n', results(i).message);
    end

    save_overlay(image, imagePoints, boardSize, group, results(i), outputDir);
    fprintf('  detected=%d, boardSize=[%g %g], corners=%d\n', ...
        results(i).detected, results(i).boardSizeSquares, results(i).cornerCount);
end

summaryTable = struct2table(results);
writetable(summaryTable, fullfile(outputDir, 'corner_summary.csv'));
allCorners = table(allGroup, allIndex, allRow, allCol, allX, allY, ...
    'VariableNames', {'Group', 'CornerIndex', 'RowIndex', 'ColumnIndex', 'X_px', 'Y_px'});
writetable(allCorners, fullfile(outputDir, 'all_corners.csv'));
save(fullfile(outputDir, 'corner_detection_results.mat'), ...
    'results', 'summaryTable', 'allCorners', 'inputRoot', 'outputDir');

fprintf('\n完成：%d/%d 组识别成功。\n', nnz([results.detected]), numel(results));
fprintf('汇总：%s\n', fullfile(outputDir, 'corner_summary.csv'));
show_detection_summary(outputDir, results);

function save_overlay(image, imagePoints, boardSize, group, result, outputDir)
fig = figure('Visible', 'off', 'Color', 'w', ...
    'Position', [80 80 min(1800, size(image, 2)) min(1400, size(image, 1))]);
cleanup = onCleanup(@() close(fig)); %#ok<NASGU>
imshow(image, []); hold on;
if result.detected
    plot(imagePoints(:, 1), imagePoints(:, 2), 'r+', ...
        'MarkerSize', 8, 'LineWidth', 1.0);
    labelStep = max(1, ceil(size(imagePoints, 1) / 80));
    labels = 1:labelStep:size(imagePoints, 1);
    text(imagePoints(labels, 1) + 5, imagePoints(labels, 2), ...
        string(labels), 'Color', 'y', 'FontSize', 8, ...
        'FontWeight', 'bold', 'Clipping', 'on');
    title(sprintf('%s: %d corners, squares [%d %d]', ...
        group, result.cornerCount, boardSize(1), boardSize(2)), ...
        'Interpreter', 'none');
else
    title(sprintf('%s: NOT DETECTED - %s', group, result.message), ...
        'Interpreter', 'none');
end
axis image;
    exportgraphics(fig, fullfile(outputDir, string(group) + "_overlay.png"), 'Resolution', 150);
end

function show_detection_summary(outputDir, results)
% Show all saved overlays in one visible review window after batch processing.
count = numel(results);
columns = min(4, max(1, ceil(sqrt(count))));
rows = ceil(count / columns);
fig = figure('Name', 'Checkerboard corner detection results', ...
    'NumberTitle', 'off', 'Color', 'w', ...
    'WindowState', 'maximized');
tiledlayout(fig, rows, columns, 'TileSpacing', 'compact', 'Padding', 'compact');
for i = 1:count
    ax = nexttile;
    overlayFile = fullfile(outputDir, string(results(i).group) + "_overlay.png");
    if isfile(overlayFile)
        imshow(imread(overlayFile), 'Parent', ax);
        title(ax, sprintf('%s: %d corners', results(i).group, ...
            results(i).cornerCount), 'Interpreter', 'none');
    else
        axis(ax, 'off');
        text(ax, 0.5, 0.5, sprintf('%s\n%s', results(i).group, ...
            results(i).message), 'HorizontalAlignment', 'center', ...
            'Interpreter', 'none', 'FontSize', 11);
    end
end
drawnow;
end
