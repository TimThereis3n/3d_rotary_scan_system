function summary = fuse_t16_multiview(reportFile,reconstructionRoot,captureRoot,calibrationFile,outputDir,o)
% 使用绝对相机到基准位姿；其他视角的前景遮挡不算冲突。
report = jsondecode(fileread(reportFile));
assert(report.finalized && report.complete,'仅融合完整且通过配准验收的扫描。');
assert(strcmp(report.coordinateUnits,'mm'),'配准单位必须是mm。');
groups = report.groups; n = numel(groups);
assert(n==report.registeredCount && all(strcmp({groups.status},'Registered')),'存在未通过配准的视角。');
data = load(calibrationFile,'cameraParams'); camera = data.cameraParams;
schedule = readtable(fullfile(captureRoot,'capture_schedule.csv'),'TextType','string');
groupIds = str2double(string(schedule.group));
position = zeros(n,1); R = cell(n,1); t = cell(n,1); maps = cell(n,1); evidence = cell(n,1);
for i = 1:n
    row = find(groupIds==groups(i).id); assert(isscalar(row),'缺少唯一姿态记录。');
    position(i) = schedule.position(row);
    R{i} = double(groups(i).globalPose.Rrow); t{i} = reshape(double(groups(i).globalPose.trow),1,3);
    assert(isequal(size(R{i}),[3,3]) && all(isfinite(R{i}(:))) && all(isfinite(t{i})) && ...
        norm(R{i}*R{i}'-eye(3),'fro')<1e-5 && abs(det(R{i})-1)<1e-5,'位姿不是有效刚体变换。');
    file = fullfile(reconstructionRoot,'groups',groups(i).name,'continuous_mapping.mat');
    m = load(file,'continuousDepthMM','continuousEvidenceMask');
    assert(isfield(m,'continuousEvidenceMask'),'缺少直接测量证据掩膜，请用新脚本重建：%s',file);
    evidence{i} = m.continuousEvidenceMask;
    maps{i} = m.continuousDepthMM; maps{i}(~evidence{i}) = NaN;
end
[~,~,positions] = unique(position); positionCount = max(positions);
assert(o.minSupportPositions>=2 && o.minSupportPositions<=positionCount,'跨方位支持数不合法。');
assert(o.minConflictPositions>=1 && o.toleranceMM>0 && o.blockPoints>0 && o.voxelMM>0,'融合参数不合法。');
assert(~isfolder(outputDir),'融合输出目录已存在。'); mkdir(outputDir);
accepted = cell(n,1); uncertain = cell(n,1); conflicting = cell(n,1);
acceptedColor = cell(n,1); uncertainColor = cell(n,1); conflictingColor = cell(n,1);
summary = repmat(struct('group','','total',0,'supported',0,'uncertain',0,'conflicting',0),n,1);
for i = 1:n
    file = fullfile(reconstructionRoot,'local_clouds',[groups(i).name,'_postprocessed_local.ply']);
    cloud = pcread(file); local = double(reshape(cloud.Location,[],3)); color = reshape(cloud.Color,[],3);
    assert(~isempty(color) && all(isfinite(local(:))),'点云必须含颜色和有限坐标。');
    globalPoints = local*R{i}+t{i}; % 每个绝对位姿仅应用一次
    support = false(size(local,1),positionCount); conflict = support;
    [pixel,~] = project_t16_camera(local,camera);
    u = round(pixel(:,1)); v = round(pixel(:,2));
    inside = u>=1 & u<=size(maps{i},2) & v>=1 & v<=size(maps{i},1);
    own = false(size(u)); own(inside) = evidence{i}(sub2ind(size(maps{i}),v(inside),u(inside)));
    support(:,positions(i)) = own;
    for j = 1:n
        if j==i, continue; end
        for first = 1:o.blockPoints:size(local,1)
            ids = first:min(first+o.blockPoints-1,size(local,1));
            target = (globalPoints(ids,:)-t{j})*R{j}';
            [pixel,z] = project_t16_camera(target,camera);
            observed = sampleDepth(maps{j},pixel,2*o.toleranceMM);
            status = classify_t16_visibility(z,observed,o.toleranceMM);
            support(ids,positions(j)) = support(ids,positions(j)) | status==1;
            conflict(ids,positions(j)) = conflict(ids,positions(j)) | status==2;
        end
    end
    bad = sum(conflict,2)>=o.minConflictPositions;
    good = ~bad & sum(support,2)>=o.minSupportPositions;
    unknown = ~bad & ~good;
    accepted{i} = single(globalPoints(good,:)); acceptedColor{i} = color(good,:);
    uncertain{i} = single(globalPoints(unknown,:)); uncertainColor{i} = color(unknown,:);
    conflicting{i} = single(globalPoints(bad,:)); conflictingColor{i} = color(bad,:);
    summary(i) = struct('group',groups(i).name,'total',size(local,1), ...
        'supported',nnz(good),'uncertain',nnz(unknown),'conflicting',nnz(bad));
    save(fullfile(outputDir,[groups(i).name,'_visibility.mat']),'good','unknown','bad','support','conflict','-v7.3');
    fprintf('[Fusion] %s: supported=%d uncertain=%d conflicting=%d\n',groups(i).name,nnz(good),nnz(unknown),nnz(bad));
end
writeCloud('fusion_supported.ply',accepted,acceptedColor);
writeCloud('fusion_unverified.ply',uncertain,uncertainColor);
writeCloud('fusion_conflicting.ply',conflicting,conflictingColor);
writetable(struct2table(summary),fullfile(outputDir,'fusion_quality.csv'));
save(fullfile(outputDir,'fusion_results.mat'),'summary','o','reportFile','reconstructionRoot','-v7.3');
assert(sum([summary.supported])>0,'没有得到跨方位支持的点；已保留未验证点和冲突点，请检查配准及阈值。');

    function writeCloud(name,points,colors)
        xyz = vertcat(points{:}); rgb = vertcat(colors{:});
        if isempty(xyz), return; end
        cloud = pcdownsample(pointCloud(xyz,'Color',rgb),'gridAverage',o.voxelMM);
        pcwrite(cloud,fullfile(outputDir,name),'Encoding','binary');
    end
end

function depth = sampleDepth(map,pixels,maxSpread)
u = floor(pixels(:,1)); v = floor(pixels(:,2)); depth = nan(size(u));
inside = u>=1 & v>=1 & u<size(map,2) & v<size(map,1);
ids = find(inside); u = u(ids); v = v(ids);
z = double([map(sub2ind(size(map),v,u)),map(sub2ind(size(map),v,u+1)), ...
    map(sub2ind(size(map),v+1,u)),map(sub2ind(size(map),v+1,u+1))]);
stable = all(isfinite(z),2) & max(z,[],2)-min(z,[],2)<=maxSpread;
du = pixels(ids,1)-u; dv = pixels(ids,2)-v;
value = z(:,1).*(1-du).*(1-dv)+z(:,2).*du.*(1-dv)+z(:,3).*(1-du).*dv+z(:,4).*du.*dv;
depth(ids(stable)) = value(stable);
end
