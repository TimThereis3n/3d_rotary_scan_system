clc;
clear;
close all;

%% 三次平面板重建的一致性分析
objectRoot = fileparts(mfilename('fullpath'));
resultsRoot = fileparts(objectRoot);
maxFitPoints = 500000;
madMultiplier = 4.0;
minimumPlaneThreshold = 0.5;

folders = dir(fullfile(objectRoot, 'board*'));
folders = folders([folders.isdir]);
numbers = zeros(numel(folders), 1);
for i = 1:numel(folders)
    token = regexp(folders(i).name, '(\d+)$', 'tokens', 'once');
    numbers(i) = str2double(token{1});
end
[~, order] = sort(numbers);
folders = folders(order);

rows = cell(numel(folders), 1);
for i = 1:numel(folders)
    folder = fullfile(folders(i).folder, folders(i).name);
    [points, sourceFile] = read_preferred_points(folder);
    rawCount = size(points, 1);
    points = points(all(isfinite(points), 2), :);
    finiteCount = size(points, 1);
    points = unique(points, 'rows', 'stable');
    uniqueCount = size(points, 1);

    fitPoints = deterministic_sample(points, maxFitPoints);
    [center, normal] = fit_plane(fitPoints);
    residual = (points-center)*normal';
    med = median(residual);
    sigma = max(1.4826*median(abs(residual-med)), 1e-9);
    threshold = max(madMultiplier*sigma, minimumPlaneThreshold);
    keep = abs(residual-med) <= threshold;
    filteredPoints = points(keep, :);

    [center, normal] = fit_plane(deterministic_sample(filteredPoints, maxFitPoints));
    residual = (filteredPoints-center)*normal';
    rows{i} = {folder, folders(i).name, sourceFile, rawCount, finiteCount, ...
        uniqueCount, size(filteredPoints, 1), nnz(~keep), ...
        normal(1), normal(2), normal(3), sqrt(mean(residual.^2)), ...
        median(abs(residual)), prctile(abs(residual), 95), ...
        prctile(abs(residual), 99), max(abs(residual)), ...
        max(residual)-min(residual), threshold};
end

result = cell2table(vertcat(rows{:}), 'VariableNames', ...
    {'Folder', 'Pose', 'SourceFile', 'RawPoints', 'FinitePoints', ...
     'UniquePoints', 'FilteredPoints', 'RemovedPoints', ...
     'NormalX', 'NormalY', 'NormalZ', 'PlaneRMSE_mm', ...
     'MedianAbsResidual_mm', 'P95AbsResidual_mm', 'P99AbsResidual_mm', ...
     'MaxAbsResidual_mm', 'PeakToValley_mm', 'FilterThreshold_mm'});

summary = table(mean(result.PlaneRMSE_mm), max(result.PlaneRMSE_mm), ...
    mean(result.P95AbsResidual_mm), max(result.PeakToValley_mm), ...
    'VariableNames', {'MeanPlaneRMSE_mm', 'MaxPlaneRMSE_mm', ...
    'MeanP95AbsResidual_mm', 'MaxPeakToValley_mm'});
writetable(result, fullfile(resultsRoot, 'board_planarity_results.csv'));
writetable(summary, fullfile(resultsRoot, 'board_planarity_summary.csv'));
save(fullfile(resultsRoot, 'board_planarity_results.mat'), ...
    'result', 'summary', 'madMultiplier');

reportFile = fullfile(resultsRoot, 'board_planarity_report.md');
fid = fopen(reportFile, 'w', 'n', 'UTF-8');
assert(fid >= 0, '无法创建报告：%s', reportFile);
cleanup = onCleanup(@() fclose(fid));
fprintf(fid, '# 平面板三次重建一致性检测\n\n');
fprintf(fid, '指标单位为 mm；残差是点到各自最佳拟合平面的有符号距离。\n\n');
fprintf(fid, '| 位姿 | 数据源 | 滤波后点数 | 平面RMSE | P95绝对残差 | P99绝对残差 | 峰谷值 |\n');
fprintf(fid, '|---|---|---:|---:|---:|---:|---:|\n');
for i = 1:height(result)
    fprintf(fid, '| %s | %s | %d | %.6f | %.6f | %.6f | %.6f |\n', ...
        result.Pose{i}, result.SourceFile{i}, result.FilteredPoints(i), ...
        result.PlaneRMSE_mm(i), result.P95AbsResidual_mm(i), ...
        result.P99AbsResidual_mm(i), result.PeakToValley_mm(i));
end
fprintf(fid, '\n## 汇总\n\n');
fprintf(fid, '- 平面RMSE均值：%.6f mm\n', summary.MeanPlaneRMSE_mm);
fprintf(fid, '- 平面RMSE最大值：%.6f mm\n', summary.MaxPlaneRMSE_mm);
fprintf(fid, '- P95绝对残差均值：%.6f mm\n', summary.MeanP95AbsResidual_mm);
fprintf(fid, '- 峰谷值最大值：%.6f mm\n', summary.MaxPeakToValley_mm);
fprintf(fid, '\n平面一致性以点到最佳拟合平面的残差统计表示；三次位姿分别拟合，不把位姿变化误判为平面误差。\n');

fprintf('\n平面板分析完成，结果已写入：%s\n', resultsRoot);

function [points, sourceFile] = read_preferred_points(folder)
    ascFiles = dir(fullfile(folder, '*.asc'));
    plyFiles = dir(fullfile(folder, '*.ply'));
    if ~isempty(ascFiles), sourceFile = fullfile(ascFiles(1).folder, ascFiles(1).name);
    elseif ~isempty(plyFiles), sourceFile = fullfile(plyFiles(1).folder, plyFiles(1).name);
    else, error('目录没有ASC或PLY点云：%s', folder); end
    [~, ~, ext] = fileparts(sourceFile);
    if strcmpi(ext, '.asc')
        fid = fopen(sourceFile, 'r');
        data = textscan(fid, '%f%f%f', 'CommentStyle', '#', 'CollectOutput', true);
        fclose(fid); points = double(data{1});
    else
        points = read_binary_ply_xyz(sourceFile);
    end
end

function points = read_binary_ply_xyz(file)
    fid = fopen(file, 'r', 'ieee-le'); assert(fid >= 0, '无法读取PLY：%s', file);
    cleanup = onCleanup(@() fclose(fid)); vertexCount = 0; isBinary = false;
    while true
        line = fgetl(fid); assert(ischar(line), 'PLY头部不完整：%s', file);
        if contains(line, 'format binary_little_endian'), isBinary = true;
        elseif startsWith(strtrim(line), 'element vertex')
            token = regexp(strtrim(line), 'element vertex\s+(\d+)', 'tokens', 'once'); vertexCount = str2double(token{1});
        elseif strcmp(strtrim(line), 'end_header'), break; end
    end
    assert(vertexCount > 0 && isBinary, '只支持二进制小端XYZ PLY。');
    points = fread(fid, [3, vertexCount], 'single=>double')';
end

function points = deterministic_sample(points, maxCount)
if size(points, 1) > maxCount, points = points(round(linspace(1, size(points, 1), maxCount)), :); end
end

function [center, normal] = fit_plane(points)
center = mean(points, 1);
[~, ~, V] = svd(points-center, 0);
normal = V(:, end)'; normal = normal/norm(normal);
end

