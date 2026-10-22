clc;
clear;
close all;

%% 立方体三次重建：三面平面一致性和三面正交性
objectRoot = fileparts(mfilename('fullpath'));
resultsRoot = fileparts(objectRoot);
maxFitPoints = 250000;
ransacIterations = 800;
planeDistanceThreshold = 0.6;

folders = dir(fullfile(objectRoot, 'cube*'));
folders = folders([folders.isdir]);
numbers = zeros(numel(folders), 1);
for i = 1:numel(folders)
    token = regexp(folders(i).name, '(\d+)$', 'tokens', 'once'); numbers(i) = str2double(token{1});
end
[~, order] = sort(numbers); folders = folders(order);

faceRows = {};
poseRows = cell(numel(folders), 1);
for i = 1:numel(folders)
    folder = fullfile(folders(i).folder, folders(i).name);
    [points, sourceFile] = read_preferred_points(folder);
    points = points(all(isfinite(points), 2), :);
    points = unique(points, 'rows', 'stable');
    sample = deterministic_sample(points, maxFitPoints);
    remaining = sample;
    normals = zeros(3, 3);
    planeRMSE = nan(3, 1);
    planeP95 = nan(3, 1);
    planeP99 = nan(3, 1);
    inlierCounts = zeros(3, 1);
    for face = 1:3
        [candidateMask, candidateNormal, candidateOffset] = ransac_plane( ...
            remaining, ransacIterations, planeDistanceThreshold, face+i);
        candidatePoints = remaining(candidateMask, :);
        [center, normal] = fit_plane(candidatePoints);
        signedResidual = (candidatePoints-center)*normal';
        med = median(signedResidual);
        sigma = max(1.4826*median(abs(signedResidual-med)), 1e-9);
        robustMask = abs(signedResidual-med) <= max(4*sigma, planeDistanceThreshold);
        candidatePoints = candidatePoints(robustMask, :);
        [center, normal] = fit_plane(candidatePoints);
        signedResidual = (candidatePoints-center)*normal';
        normals(face, :) = normal;
        planeRMSE(face) = sqrt(mean(signedResidual.^2));
        planeP95(face) = prctile(abs(signedResidual), 95);
        planeP99(face) = prctile(abs(signedResidual), 99);
        inlierCounts(face) = size(candidatePoints, 1);
        faceRows(end+1, :) = {folders(i).name, face, sourceFile, ...
            size(candidatePoints, 1), planeRMSE(face), planeP95(face), ...
            planeP99(face), max(signedResidual)-min(signedResidual), ...
            normal(1), normal(2), normal(3)}; %#ok<SAGROW>
        remaining = remaining(~candidateMask, :);
        if size(remaining, 1) < 20, break; end
    end

    angles = nan(3, 1); orthErrors = nan(3, 1);
    pair = [1 2; 1 3; 2 3];
    for k = 1:3
        dotValue = min(1, abs(dot(normals(pair(k,1),:), normals(pair(k,2),:))));
        angles(k) = acosd(dotValue); orthErrors(k) = abs(90-angles(k));
    end
    poseRows{i} = {folders(i).name, sourceFile, size(points, 1), ...
        sum(inlierCounts), mean(planeRMSE, 'omitnan'), max(planeRMSE), ...
        angles(1), angles(2), angles(3), max(orthErrors), mean(orthErrors)};
end

faceResult = cell2table(faceRows, 'VariableNames', ...
    {'Pose', 'Face', 'SourceFile', 'InlierPoints', 'PlaneRMSE_mm', ...
     'P95AbsResidual_mm', 'P99AbsResidual_mm', 'PeakToValley_mm', ...
     'NormalX', 'NormalY', 'NormalZ'});
poseResult = cell2table(vertcat(poseRows{:}), 'VariableNames', ...
    {'Pose', 'SourceFile', 'UniquePoints', 'ThreeFaceInliers', ...
     'MeanPlaneRMSE_mm', 'MaxPlaneRMSE_mm', 'Angle12_deg', ...
     'Angle13_deg', 'Angle23_deg', 'MaxOrthogonalityError_deg', ...
     'MeanOrthogonalityError_deg'});

summary = table(mean(poseResult.MeanPlaneRMSE_mm), max(poseResult.MaxPlaneRMSE_mm), ...
    max(poseResult.MaxOrthogonalityError_deg), ...
    'VariableNames', {'MeanPlaneRMSE_mm', 'MaxPlaneRMSE_mm', ...
    'MaxOrthogonalityError_deg'});
writetable(faceResult, fullfile(resultsRoot, 'cube_plane_results.csv'));
writetable(poseResult, fullfile(resultsRoot, 'cube_orthogonality_results.csv'));
writetable(summary, fullfile(resultsRoot, 'cube_geometry_summary.csv'));
save(fullfile(resultsRoot, 'cube_geometry_results.mat'), ...
    'faceResult', 'poseResult', 'summary', 'planeDistanceThreshold');

reportFile = fullfile(resultsRoot, 'cube_geometry_report.md');
fid = fopen(reportFile, 'w', 'n', 'UTF-8');
assert(fid >= 0, '无法创建报告：%s', reportFile);
cleanup = onCleanup(@() fclose(fid));
fprintf(fid, '# 立方体三次重建几何检测\n\n');
fprintf(fid, '平面残差单位为 mm；夹角为法向量的锐角，理想正交角为90度。\n\n');
fprintf(fid, '| 位姿 | 面1 RMSE | 面2 RMSE | 面3 RMSE | 面1-2角度 | 面1-3角度 | 面2-3角度 | 最大正交误差 |\n');
fprintf(fid, '|---|---:|---:|---:|---:|---:|---:|---:|\n');
for i = 1:height(poseResult)
    fprintf(fid, '| %s | %.6f | %.6f | %.6f | %.5f | %.5f | %.5f | %.5f° |\n', ...
        poseResult.Pose{i}, faceResult.PlaneRMSE_mm((i-1)*3+1), ...
        faceResult.PlaneRMSE_mm((i-1)*3+2), faceResult.PlaneRMSE_mm((i-1)*3+3), ...
        poseResult.Angle12_deg(i), poseResult.Angle13_deg(i), ...
        poseResult.Angle23_deg(i), poseResult.MaxOrthogonalityError_deg(i));
end
fprintf(fid, '\n## 汇总\n\n');
fprintf(fid, '- 三组平均平面RMSE：%.6f mm\n', summary.MeanPlaneRMSE_mm);
fprintf(fid, '- 单面最大平面RMSE：%.6f mm\n', summary.MaxPlaneRMSE_mm);
fprintf(fid, '- 最大正交性偏差：%.5f°\n', summary.MaxOrthogonalityError_deg);
fprintf(fid, '\n三面分别用RANSAC提取，再以SVD拟合平面；夹角由三组平面法向量计算。棱边和明显离群点不参与单面残差统计。\n');

fprintf('\n立方体分析完成，结果已写入：%s\n', resultsRoot);

function [points, sourceFile] = read_preferred_points(folder)
    ascFiles = dir(fullfile(folder, '*.asc')); plyFiles = dir(fullfile(folder, '*.ply'));
    if ~isempty(ascFiles), sourceFile = fullfile(ascFiles(1).folder, ascFiles(1).name);
    elseif ~isempty(plyFiles), sourceFile = fullfile(plyFiles(1).folder, plyFiles(1).name);
    else, error('目录没有ASC或PLY点云：%s', folder); end
    [~, ~, ext] = fileparts(sourceFile);
    if strcmpi(ext, '.asc')
        fid = fopen(sourceFile, 'r'); data = textscan(fid, '%f%f%f', ...
            'CommentStyle', '#', 'CollectOutput', true); fclose(fid); points = double(data{1});
    else, points = read_binary_ply_xyz(sourceFile); end
end

function points = read_binary_ply_xyz(file)
    fid = fopen(file, 'r', 'ieee-le'); assert(fid >= 0, '无法读取PLY：%s', file); cleanup = onCleanup(@() fclose(fid));
    vertexCount = 0; isBinary = false;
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

function [mask, center, offset] = ransac_plane(points, iterations, threshold, seed)
rng(seed, 'twister'); n = size(points, 1); bestCount = 0; center = []; offset = 0; mask = false(n,1);
for k = 1:iterations
    ids = randperm(n, 3); a = points(ids(1),:); b = points(ids(2),:); c = points(ids(3),:);
    normal = cross(b-a, c-a); normNormal = norm(normal);
    if normNormal < 1e-9, continue; end
    normal = normal/normNormal; candidateOffset = -dot(normal, a);
    distance = abs(points*normal'+candidateOffset); candidateMask = distance <= threshold;
    count = nnz(candidateMask);
    if count > bestCount, bestCount = count; mask = candidateMask; center = normal; offset = candidateOffset; end
end
assert(bestCount >= 20, 'RANSAC没有找到足够大的平面。');
end

function [center, normal] = fit_plane(points)
center = mean(points, 1); [~, ~, V] = svd(points-center, 0); normal = V(:, end)'; normal = normal/norm(normal);
end

