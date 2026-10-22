clc;
clear;
close all;

%% 球体重建的绝对尺寸精度分析
objectRoot = fileparts(mfilename('fullpath'));
resultsRoot = fileparts(objectRoot);
nominalDiameterMM = 38.1;
maxFitPoints = 500000;
madMultiplier = 4.0;

folders = dir(fullfile(objectRoot, 'ball*'));
folders = folders([folders.isdir]);
folderNumbers = zeros(numel(folders), 1);
for i = 1:numel(folders)
    token = regexp(folders(i).name, '(\d+)$', 'tokens', 'once');
    if isempty(token)
        folderNumbers(i) = inf;
    else
        folderNumbers(i) = str2double(token{1});
    end
end
[~, order] = sort(folderNumbers);
folders = folders(order);
assert(numel(folders) >= 1, '没有找到ball1、ball2等位姿目录。');

rows = cell(numel(folders), 1);
for i = 1:numel(folders)
    folder = fullfile(folders(i).folder, folders(i).name);
    [points, sourceFile] = read_preferred_points(folder);
    rawCount = size(points, 1);
    points = points(all(isfinite(points), 2), :);
    finiteCount = size(points, 1);
    points = unique(points, 'rows', 'stable');
    uniqueCount = size(points, 1);
    assert(uniqueCount >= 100, '%s有效点太少。', folders(i).name);

    fitPoints = deterministic_sample(points, maxFitPoints);
    [center, radius] = algebraic_sphere_fit(fitPoints);
    [center, radius] = robust_sphere_fit(fitPoints, center, radius);
    firstResidual = vecnorm(points-center, 2, 2)-radius;
    residualMedian = median(firstResidual);
    robustSigma = max(1.4826*median(abs(firstResidual-residualMedian)), 1e-9);
    threshold = madMultiplier*robustSigma;
    keep = abs(firstResidual-residualMedian) <= threshold;
    filteredPoints = points(keep, :);

    [finalCenter, finalRadius] = algebraic_sphere_fit( ...
        deterministic_sample(filteredPoints, maxFitPoints));
    [finalCenter, finalRadius] = robust_sphere_fit( ...
        deterministic_sample(filteredPoints, maxFitPoints), ...
        finalCenter, finalRadius);
    residual = vecnorm(filteredPoints-finalCenter, 2, 2)-finalRadius;
    diameter = 2*finalRadius;
    diameterError = diameter-nominalDiameterMM;

    rows{i} = {folder, folders(i).name, sourceFile, rawCount, finiteCount, ...
        uniqueCount, size(filteredPoints, 1), nnz(~keep), ...
        finalCenter(1), finalCenter(2), finalCenter(3), diameter, ...
        diameterError, 100*diameterError/nominalDiameterMM, ...
        sqrt(mean(residual.^2)), median(abs(residual)), ...
        prctile(abs(residual), 95), prctile(abs(residual), 99), ...
        threshold};
end

result = cell2table(vertcat(rows{:}), 'VariableNames', ...
    {'Folder', 'Pose', 'SourceFile', 'RawPoints', 'FinitePoints', ...
     'UniquePoints', 'FilteredPoints', 'RemovedPoints', ...
     'CenterX_mm', 'CenterY_mm', 'CenterZ_mm', 'Diameter_mm', ...
     'DiameterError_mm', 'DiameterErrorPercent', 'FitRMSE_mm', ...
     'MedianAbsResidual_mm', 'P95AbsResidual_mm', 'P99AbsResidual_mm', ...
     'FilterThreshold_mm'});

summary = table(mean(result.Diameter_mm), std(result.Diameter_mm, 0), ...
    max(result.Diameter_mm)-min(result.Diameter_mm), ...
    mean(result.DiameterError_mm), max(abs(result.DiameterError_mm)), ...
    'VariableNames', {'MeanDiameter_mm', 'DiameterStd_mm', ...
    'DiameterRange_mm', 'MeanSignedError_mm', 'MaxAbsError_mm'});

writetable(result, fullfile(resultsRoot, 'ball_precision_results.csv'));
writetable(summary, fullfile(resultsRoot, 'ball_precision_summary.csv'));
save(fullfile(resultsRoot, 'ball_precision_results.mat'), ...
    'result', 'summary', 'nominalDiameterMM', 'madMultiplier');

reportFile = fullfile(resultsRoot, 'ball_precision_report.md');
fid = fopen(reportFile, 'w', 'n', 'UTF-8');
assert(fid >= 0, '无法创建报告：%s', reportFile);
cleanup = onCleanup(@() fclose(fid));
fprintf(fid, '# 球体三次重建绝对尺寸精度\n\n');
fprintf(fid, '标称直径：%.6f mm；1/1000允许绝对误差：%.6f mm。\n\n', ...
    nominalDiameterMM, nominalDiameterMM/1000);
fprintf(fid, '| 位姿 | 数据源 | 点数 | 滤波后点数 | 拟合直径(mm) | 直径误差(mm) | 相对误差(%%) | RMSE(mm) | P95绝对残差(mm) |\n');
fprintf(fid, '|---|---|---:|---:|---:|---:|---:|---:|---:|\n');
for i = 1:height(result)
    fprintf(fid, '| %s | %s | %d | %d | %.6f | %+.6f | %+.4f | %.6f | %.6f |\n', ...
        result.Pose{i}, result.SourceFile{i}, result.UniquePoints(i), ...
        result.FilteredPoints(i), result.Diameter_mm(i), ...
        result.DiameterError_mm(i), result.DiameterErrorPercent(i), ...
        result.FitRMSE_mm(i), result.P95AbsResidual_mm(i));
end
fprintf(fid, '\n## 三次结果\n\n');
fprintf(fid, '- 直径均值：%.6f mm\n', summary.MeanDiameter_mm);
fprintf(fid, '- 三次直径标准差：%.6f mm\n', summary.DiameterStd_mm);
fprintf(fid, '- 三次直径范围：%.6f mm\n', summary.DiameterRange_mm);
fprintf(fid, '- 最大绝对直径误差：%.6f mm\n', summary.MaxAbsError_mm);
fprintf(fid, '- 结论：%s\n', ternary(abs(summary.MaxAbsError_mm) <= nominalDiameterMM/1000, ...
    '满足1/1000直径误差要求。', '不满足1/1000直径误差要求。'));

fprintf('\n球体分析完成，结果已写入：%s\n', resultsRoot);

function [points, sourceFile] = read_preferred_points(folder)
    ascFiles = dir(fullfile(folder, '*.asc'));
    plyFiles = dir(fullfile(folder, '*.ply'));
    if ~isempty(ascFiles)
        sourceFile = fullfile(ascFiles(1).folder, ascFiles(1).name);
    elseif ~isempty(plyFiles)
        sourceFile = fullfile(plyFiles(1).folder, plyFiles(1).name);
    else
        error('目录没有ASC或PLY点云：%s', folder);
    end
    [~, ~, ext] = fileparts(sourceFile);
    if strcmpi(ext, '.asc')
        fid = fopen(sourceFile, 'r');
        data = textscan(fid, '%f%f%f', 'CommentStyle', '#', ...
            'CollectOutput', true);
        fclose(fid);
        points = double(data{1});
    else
        points = read_binary_ply_xyz(sourceFile);
    end
end

function points = read_binary_ply_xyz(file)
    fid = fopen(file, 'r', 'ieee-le');
    assert(fid >= 0, '无法读取PLY：%s', file);
    cleanup = onCleanup(@() fclose(fid));
    vertexCount = 0;
    isBinary = false;
    while true
        line = fgetl(fid);
        assert(ischar(line), 'PLY头部不完整：%s', file);
        if contains(line, 'format binary_little_endian')
            isBinary = true;
        elseif startsWith(strtrim(line), 'element vertex')
            token = regexp(strtrim(line), 'element vertex\s+(\d+)', 'tokens', 'once');
            vertexCount = str2double(token{1});
        elseif strcmp(strtrim(line), 'end_header')
            break;
        end
    end
    assert(vertexCount > 0 && isBinary, '当前函数只支持二进制小端XYZ PLY。');
    values = fread(fid, [3, vertexCount], 'single=>double');
    points = values';
end

function points = deterministic_sample(points, maxCount)
    if size(points, 1) <= maxCount
        return;
    end
    indices = round(linspace(1, size(points, 1), maxCount));
    points = points(indices, :);
end

function [center, radius] = algebraic_sphere_fit(points)
    origin = mean(points, 1);
    shifted = points-origin;
    solution = [2*shifted, ones(size(points, 1), 1)]\sum(shifted.^2, 2);
    center = origin+solution(1:3)';
    radius = sqrt(solution(4)+sum(solution(1:3).^2));
end

function [center, radius] = robust_sphere_fit(points, center, radius)
    for iteration = 1:20 %#ok<NASGU>
        vectors = points-center;
        distances = vecnorm(vectors, 2, 2);
        residual = distances-radius;
        med = median(residual);
        sigma = max(1.4826*median(abs(residual-med)), 1e-9);
        u = (residual-med)/(4.685*sigma);
        weights = (1-u.^2).^2;
        weights(abs(u) >= 1) = 0;
        jacobian = [-vectors./distances, -ones(size(points, 1), 1)];
        sw = sqrt(weights);
        delta = (jacobian.*sw)\(-residual.*sw);
        center = center+delta(1:3)';
        radius = radius+delta(4);
        if norm(delta) < 1e-10
            break;
        end
    end
end

function value = ternary(condition, trueValue, falseValue)
if condition, value = trueValue; else, value = falseValue; end
end

