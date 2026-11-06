function result = check_t16_loop(reportFile,localRoot,captureRoot,outputDir,o)
% 仅检查首尾方位在当前全局位姿下的几何一致性，不强行闭合或修改位姿。
report = jsondecode(fileread(reportFile)); groups = report.groups;
schedule = readtable(fullfile(captureRoot,'capture_schedule.csv'),'TextType','string');
ids = str2double(string(schedule.group)); positions = nan(numel(groups),1);
for i = 1:numel(groups)
    row = find(ids==groups(i).id); assert(isscalar(row),'缺少首尾检查的姿态记录。');
    positions(i) = schedule.position(row);
end
first = find(positions==min(positions)); last = find(positions==max(positions));
assert(min(positions)<max(positions),'首尾方位相同，无法检查。');
clouds = cell(numel(groups),1);
for i = [first;last]'
    group = groups(i); pc = pcread(fullfile(localRoot,[group.name,'_postprocessed_local.ply']));
    pc = pcdownsample(pc,'gridAverage',o.voxelMM);
    clouds{i} = double(pc.Location)*double(group.globalPose.Rrow)+reshape(double(group.globalPose.trow),1,3);
end
rows = [];
for i = last'
    for j = first'
        a = clouds{i}; b = clouds{j};
        [~,forward] = knnsearch(b,a); [~,backward] = knnsearch(a,b);
        overlap = min(mean(forward<=o.distanceMM),mean(backward<=o.distanceMM));
        forward = sort(forward); backward = sort(backward);
        nf = max(1,ceil(numel(forward)*o.trimFraction)); nb = max(1,ceil(numel(backward)*o.trimFraction));
        rmse = sqrt(mean([forward(1:nf).^2;backward(1:nb).^2]));
        rows = [rows;groups(i).id,groups(j).id,overlap,rmse]; %#ok<AGROW>
    end
end
passed = rows(:,3)>=o.minOverlap & rows(:,4)<=o.maxRMSEMM;
result = struct('passed',any(passed),'pairs',rows,'options',o);
if ~isfolder(outputDir), mkdir(outputDir); end
writetable(array2table(rows,'VariableNames',{'sourceId','targetId','overlap','rmseMM'}),fullfile(outputDir,'loop_quality.csv'));
save(fullfile(outputDir,'loop_quality.mat'),'result');
fprintf('[Loop] accepted %d/%d first/last azimuth pairs.\n',nnz(passed),size(rows,1));
end
