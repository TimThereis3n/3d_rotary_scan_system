if ~exist('reconstructionRequest','var')
    clear;
    clc;
end

%% 参数
scriptDir = fileparts(mfilename('fullpath'));
inputDir = fullfile(scriptDir,'..','image_saved','static_objects','david2'); % 一组14帧原图
frameCount = 14; % 14四位全周期，16五位半周期
calibrationFile = fullfile(scriptDir,'depth_results','calibration_20261103_170820_289', ...
    'depth_calibration_t16_cyclic.mat');              % 同一套相机与投影仪的标定
outputDir = fullfile(scriptDir,'results',['recon_',char(datetime('now','Format','yyyyMMdd_HHmmss_SSS'))]);
depthToleranceMM = 2;  % 允许深度拟合在标定端点附近的小偏差
reconstructionWrapGuard = 0.25; % rad，屏蔽相移跨周附近的 Gray 错周
calibrationMaxGapPx = 16;     % 可补偿的标定窄缝宽度，0关闭
calibrationMaxDisagreementMM = 3.5; % 左右标定表对同一相位的最大预测差
phaseRecoveryMaxGapPx = 12;   % 用两侧可靠点恢复周期号，0关闭
phaseRecoveryMinModulation = 4; % 弱信号仅进入两侧一致性恢复
surfaceRefineMaxShiftMM = 0.15; % 额外输出局部平滑点云，0关闭
continuousMappingModelFile = fullfile(scriptDir,'depth_results','continuous_mapping','continuous_model_s9_q1.mat'); % 空字符串关闭
continuousSeamMaxGapPx = 40; % 连续映射后，依据实测相位恢复短缝；0关闭
continuousSeamDirection = 0; % 0左右与上下独立判断，1仅左右，2仅上下
continuousGrayStrongThreshold = 0.2; % 恢复点不得违背此归一化强度以上的Gray信号
continuousQuadraticRadii = [6,10,16,24]; % 二维曲面邻域半径；空数组关闭
previewMaxGapPx = 12;         % 单独导出窄缝补点预览，0关闭
previewMaxDepthStepMM = 0.8;  % 缝两端最大深度差
blockCols = 128;       % 按列读取标定表，控制内存
showDiagnostics = true;
writeRawCloud = true; % 单视角保留旧映射点云作对照；多视角默认关闭重复输出

% 多视角入口仅覆盖明确列出的参数，直接运行仍使用顶部默认值。
if exist('reconstructionRequest','var')
    allowed = {'inputDir','outputDir','frameCount','calibrationFile','continuousMappingModelFile', ...
        'showDiagnostics','surfaceRefineMaxShiftMM','previewMaxGapPx','continuousQuadraticRadii', ...
        'continuousSeamMaxGapPx','phaseRecoveryMaxGapPx','blockCols','writeRawCloud'};
    fields = fieldnames(reconstructionRequest);
    for i = 1:numel(fields)
        name = fields{i}; assert(ismember(name,allowed),'未知重建参数：%s',name);
        eval([name,' = reconstructionRequest.(name);']);
    end
    clear reconstructionRequest;
end
assert(ismember(frameCount,[14,16]),'每组帧数必须是14或16。');
grayBits = 4+(frameCount==16);
phaseOrderAudit = struct();

assert(isfolder(inputDir),'找不到采集目录：%s',inputDir);
assert(isfile(calibrationFile),'找不到标定文件：%s',calibrationFile);
assert(~isfolder(outputDir) && ~isfile(outputDir),'输出目录已存在：%s',outputDir);
validateattributes(blockCols,{'numeric'},{'scalar','integer','positive'});
validateattributes(depthToleranceMM,{'numeric'},{'scalar','nonnegative','finite'});
validateattributes(reconstructionWrapGuard,{'numeric'},{'scalar','nonnegative','<',pi});
validateattributes(calibrationMaxGapPx,{'numeric'},{'scalar','integer','nonnegative','finite'});
validateattributes(calibrationMaxDisagreementMM,{'numeric'},{'scalar','positive','finite'});
validateattributes(phaseRecoveryMaxGapPx,{'numeric'},{'scalar','integer','nonnegative','finite'});
validateattributes(phaseRecoveryMinModulation,{'numeric'},{'scalar','positive','finite'});
validateattributes(surfaceRefineMaxShiftMM,{'numeric'},{'scalar','nonnegative','finite'});
validateattributes(continuousSeamMaxGapPx,{'numeric'},{'scalar','integer','nonnegative','finite'});
assert(ismember(continuousSeamDirection,[0,1,2]),'连续恢复方向必须是0、1或2。');
validateattributes(continuousGrayStrongThreshold,{'numeric'},{'scalar','positive','finite'});
if ~isempty(continuousQuadraticRadii)
    validateattributes(continuousQuadraticRadii,{'numeric'},{'vector','integer','positive','finite'});
end
validateattributes(previewMaxGapPx,{'numeric'},{'scalar','integer','nonnegative'});
validateattributes(previewMaxDepthStepMM,{'numeric'},{'scalar','positive','finite'});
cal = matfile(calibrationFile);
info = cal.info;
assert(strcmp(info.format,'pst16_cyclic_depth_v1') && info.completed, ...
    '需要已完成的 T16 循环相位标定。');
assert(info.period==16 && info.grayBits==4 && info.cycleRangeRad==32*pi && ...
    ismember(info.polyOrder,[1,2]),'标定参数与 T16 四位循环 Gray 图案不匹配。');
H = info.imageSize(1); W = info.imageSize(2);
cameraParams = cal.cameraParams;
assert(isequal(double(cameraParams.ImageSize),double([H,W])),'相机内参与标定表的图像尺寸不一致。');
K = double(cameraParams.IntrinsicMatrix');

%% 解码：直接复用标定时的门限
if frameCount==16 || (isfile(fullfile(inputDir,'GC5.bmp')) && isfile(fullfile(inputDir,'GC5_inv.bmp')))
    phaseOrderAudit = validate_t16_phase_order(inputDir);
end
decodeOptions = info.phaseOptions;
decodeOptions.recoveryMinModulation = phaseRecoveryMinModulation;
[cyclicPhase,phaseMask,whiteReference,candidateWrapped] = decode_t16_cyclic(inputDir,H,W,grayBits,decodeOptions);
continuousCandidateWrapped = candidateWrapped;
fprintf('循环相位解码完成：%d 个有效像素。\n',nnz(phaseMask));
wrapped = mod(cyclicPhase,2*pi);
wrapRiskMask = phaseMask & min(wrapped,2*pi-wrapped)<=reconstructionWrapGuard;
if frameCount==16, wrapRiskMask(:) = false; end % 半周期编码不再按整周期边界挖缝
reconstructionPhaseMask = phaseMask & ~wrapRiskMask;
clear wrapped;

%% 逐像素选唯一循环分支，拟合深度并反投影
[depthMM,calibrationRecoveryMask,calibratedCount,uniqueCount] = mapDepth(cyclicPhase, ...
    reconstructionPhaseMask,cal,info,blockCols,depthToleranceMM,calibrationMaxGapPx,calibrationMaxDisagreementMM);
phaseRecoveryMask = false(H,W);
if phaseRecoveryMaxGapPx>0
    candidateWrapped(reconstructionPhaseMask) = NaN;
    [candidatePhase,depthPrior] = proposePhaseRecovery(cyclicPhase,depthMM,candidateWrapped, ...
        whiteReference,info.cycleRangeRad,phaseRecoveryMaxGapPx);
    [candidateDepth,neighborCalibration] = mapDepth(candidatePhase,isfinite(candidatePhase), ...
        cal,info,blockCols,depthToleranceMM,calibrationMaxGapPx,calibrationMaxDisagreementMM);
    % 深度预测只做验收，输出深度取自目标像素的相位。
    phaseRecoveryMask = ~isfinite(depthMM) & abs(candidateDepth-depthPrior)<=0.6;
    depthMM(phaseRecoveryMask) = candidateDepth(phaseRecoveryMask);
    cyclicPhase(phaseRecoveryMask) = candidatePhase(phaseRecoveryMask);
    calibrationRecoveryMask = calibrationRecoveryMask | (phaseRecoveryMask & neighborCalibration);
    clear candidatePhase depthPrior candidateDepth neighborCalibration;
end
clear candidateWrapped;

%% 保存相位、深度、掩膜与点云
validMask = isfinite(depthMM);
pointCount = nnz(validMask);
previewFill = fillPreviewGaps(depthMM,validMask,phaseMask | phaseRecoveryMask,whiteReference,previewMaxGapPx,previewMaxDepthStepMM);
previewFillMask = isfinite(previewFill);
stats = struct('phaseValidCount',nnz(phaseMask),'wrapRejectedCount',nnz(wrapRiskMask), ...
    'calibratedCount',calibratedCount, ...
    'uniqueBranchCount',uniqueCount,'pointCount',pointCount,'validRatio',pointCount/(H*W), ...
    'calibrationRecoveredCount',nnz(calibrationRecoveryMask),'phaseRecoveredCount',nnz(phaseRecoveryMask), ...
    'previewFillCount',nnz(previewFillMask));
result = struct('cyclicPhase',cyclicPhase,'phaseMask',phaseMask,'depthMM',depthMM, ...
    'wrapRiskMask',wrapRiskMask,'validMask',validMask,'whiteReference',whiteReference,'stats',stats, ...
    'inputDir',inputDir,'calibrationFile',calibrationFile,'depthToleranceMM',depthToleranceMM, ...
    'reconstructionWrapGuard',reconstructionWrapGuard,'previewFillMask',previewFillMask, ...
    'calibrationRecoveryMask',calibrationRecoveryMask,'calibrationMaxGapPx',calibrationMaxGapPx, ...
    'calibrationMaxDisagreementMM',calibrationMaxDisagreementMM, ...
    'phaseRecoveryMask',phaseRecoveryMask,'phaseRecoveryMaxGapPx',phaseRecoveryMaxGapPx, ...
    'phaseRecoveryMinModulation',phaseRecoveryMinModulation,'surfaceRefineMaxShiftMM',surfaceRefineMaxShiftMM, ...
    'previewMaxGapPx',previewMaxGapPx,'previewMaxDepthStepMM',previewMaxDepthStepMM,'frameCount',frameCount, ...
    'phaseOrderAudit',phaseOrderAudit);
mkdir(outputDir);
save(fullfile(outputDir,'reconstruction_results.mat'),'result','-v7.3');
imwrite(validMask,fullfile(outputDir,'valid_mask.png'));
imwrite(calibrationRecoveryMask,fullfile(outputDir,'calibration_recovery_mask.png'));
imwrite(phaseRecoveryMask,fullfile(outputDir,'phase_recovery_mask.png'));
fprintf('解码有效 %d；初筛跨周剔除 %d；直接查表唯一分支 %d；周期号恢复 %d；输出点 %d。\n', ...
    stats.phaseValidCount,stats.wrapRejectedCount,uniqueCount,stats.phaseRecoveredCount,pointCount);
fprintf('结果目录：%s\n',outputDir);
if pointCount==0
    warning('没有可重建点；请检查采集图案、标定覆盖和目标工作距离。');
    return;
end

[row,col] = find(validMask);
xyz = single(projectDepth(col,row,double(depthMM(validMask)),K,cameraParams));
gray = whiteReference(validMask);
cloud = pointCloud(xyz,'Color',repmat(gray,1,3));
if writeRawCloud, pcwrite(cloud,fullfile(outputDir,'cloud.ply'),'Encoding','binary'); end
displayXYZ = xyz; displayGray = gray; displayDepth = depthMM;
if ~isempty(continuousMappingModelFile)
    [continuousDepthMM,continuousStats] = apply_continuous_mapping(cyclicPhase,depthMM, ...
        continuousMappingModelFile,calibrationFile,reconstructionWrapGuard*(frameCount==14));
    continuousAnchorDepthMM = continuousDepthMM;
    continuousSeamRecoveryMask = false(H,W);
    continuousRecoveredPhase = nan(H,W,'single');
    if continuousSeamMaxGapPx>0
        [continuousDepthMM,continuousSeamRecoveryMask,continuousRecoveredPhase,continuousRecoveryDetails] = ...
            recover_continuous_seams(continuousDepthMM,continuousCandidateWrapped,whiteReference, ...
            continuousMappingModelFile,calibrationFile,continuousSeamMaxGapPx,continuousSeamDirection);
        continuousStats.recoveryDetails = continuousRecoveryDetails;
        [continuousSeamRecoveryMask,continuousGrayRejectedMask] = validate_recovered_gray( ...
            continuousRecoveredPhase,continuousSeamRecoveryMask,inputDir,continuousGrayStrongThreshold,continuousCandidateWrapped,grayBits);
        continuousDepthMM(continuousGrayRejectedMask) = NaN;
        continuousRecoveredPhase(continuousGrayRejectedMask) = NaN;
        continuousStats.grayRejectedCount = nnz(continuousGrayRejectedMask);
    end
    continuousStats.seamRecoveredCount = nnz(continuousSeamRecoveryMask);
    continuousQuadraticMask = false(H,W);
    if ~isempty(continuousQuadraticRadii)
        [continuousDepthMM,continuousQuadraticMask,quadraticPhase,quadraticDetails] = ...
            recover_quadratic_seams(continuousDepthMM,continuousAnchorDepthMM,continuousCandidateWrapped, ...
            continuousMappingModelFile,calibrationFile,inputDir,continuousQuadraticRadii,continuousGrayStrongThreshold,grayBits);
        continuousRecoveredPhase(continuousQuadraticMask) = quadraticPhase(continuousQuadraticMask);
        continuousStats.quadraticDetails = quadraticDetails;
    end
    continuousStats.quadraticRecoveredCount = nnz(continuousQuadraticMask);
    continuousStats.pointCount = nnz(isfinite(continuousDepthMM));
    continuousMask = isfinite(continuousDepthMM);
    continuousEvidenceMask = continuousMask & phaseMask & ~phaseRecoveryMask;
    [continuousRow,continuousCol] = find(continuousMask);
    continuousXYZ = single(projectDepth(continuousCol,continuousRow, ...
        double(continuousDepthMM(continuousMask)),K,cameraParams));
    continuousGray = whiteReference(continuousMask);
    continuousCloud = pointCloud(continuousXYZ,'Color',repmat(continuousGray,1,3));
    pcwrite(continuousCloud,fullfile(outputDir,'cloud_continuous.ply'),'Encoding','binary');
    save(fullfile(outputDir,'continuous_mapping.mat'),'continuousDepthMM','continuousStats', ...
        'continuousMappingModelFile','continuousSeamRecoveryMask','continuousRecoveredPhase','continuousQuadraticMask', ...
        'continuousEvidenceMask','-v7.3');
    fprintf('连续映射输出 %d 点；相对原映射深度变化中位数 %.4f mm，P95 %.4f mm。\n', ...
        continuousStats.pointCount,continuousStats.medianChangeMM,continuousStats.p95ChangeMM);
    fprintf('连续映射新增 %d 个原始相位有测量值、深度分支唯一的点。\n',continuousStats.additionalMeasuredCount);
    fprintf('连续映射短缝恢复 %d 个实测相位点。\n',continuousStats.seamRecoveredCount);
    fprintf('二维曲面恢复 %d 个实测相位点。\n',continuousStats.quadraticRecoveredCount);
    fprintf('连续映射点云：%s\n',fullfile(outputDir,'cloud_continuous.ply'));
    displayXYZ = continuousXYZ; displayGray = continuousGray; displayDepth = continuousDepthMM;
end
if any(previewFillMask(:))
    [row,col] = find(previewFillMask);
    fillXYZ = single(projectDepth(col,row,double(previewFill(previewFillMask)),K,cameraParams));
    fillGray = whiteReference(previewFillMask);
    previewCloud = pointCloud([xyz;fillXYZ],'Color',repmat([gray;fillGray],1,3));
    pcwrite(previewCloud,fullfile(outputDir,'cloud_preview_gapfilled.ply'),'Encoding','binary');
    imwrite(previewFillMask,fullfile(outputDir,'preview_fill_mask.png'));
    fprintf('预览点云补入 %d 个窄缝插值点。\n',stats.previewFillCount);
end
if surfaceRefineMaxShiftMM>0
    refinedDepthMM = refineSurface(depthMM,surfaceRefineMaxShiftMM);
    [surfaceRow,surfaceCol] = find(validMask);
    refinedXYZ = single(projectDepth(surfaceCol,surfaceRow, ...
        double(refinedDepthMM(validMask)),K,cameraParams));
    refinedCloud = pointCloud(refinedXYZ,'Color',repmat(gray,1,3));
    pcwrite(refinedCloud,fullfile(outputDir,'cloud_surface_refined.ply'),'Encoding','binary');
    save(fullfile(outputDir,'surface_refined.mat'),'refinedDepthMM','surfaceRefineMaxShiftMM','-v7.3');
    fprintf('局部平滑完成：深度最大改动 %.4f mm。\n',max(abs(refinedDepthMM(validMask)-depthMM(validMask))));
end
if showDiagnostics
    figure('Name','T16 单视角重建','Color','w');
    tiledlayout(1,2,'Padding','compact');
    nexttile;
    imagesc(displayDepth,'AlphaData',isfinite(displayDepth)); axis image; colorbar; title('相机 Z (mm)');
    ax = nexttile;
    step = max(1,ceil(size(displayXYZ,1)/500000));
    pcshow(displayXYZ(1:step:end,:),repmat(displayGray(1:step:end),1,3), ...
        'Parent',ax,'VerticalAxis','Y','VerticalAxisDir','Down');
    title('单视角点云 (mm)');
end

function refined = refineSurface(depth,maxShift)
% 在有效点的5x5邻域内做两轮双边平滑，限制累计深度改动。
refined = depth;
valid = isfinite(depth);
[H,W] = size(depth);
for iteration = 1:2
    numerator = zeros(H,W,'single');
    denominator = zeros(H,W,'single');
    for dy = -2:2
        rows = max(1,1-dy):min(H,H-dy);
        for dx = -2:2
            cols = max(1,1-dx):min(W,W-dx);
            center = refined(rows,cols);
            neighbor = refined(rows+dy,cols+dx);
            delta = neighbor-center;
            weight = exp(single(-0.5*((dx*dx+dy*dy)/1.44+(delta/0.25).^2)));
            ok = isfinite(delta) & abs(delta)<=0.6;
            weight(~ok) = 0;
            neighbor(~ok) = 0;
            numerator(rows,cols) = numerator(rows,cols)+weight.*neighbor;
            denominator(rows,cols) = denominator(rows,cols)+weight;
        end
    end
    candidate = numerator(valid)./denominator(valid);
    refined(valid) = min(depth(valid)+maxShift,max(depth(valid)-maxShift,candidate));
end
end

function [depth,recovered,calibratedCount,uniqueCount] = mapDepth(phase,mask,cal,info,blockCols,tolerance,maxGap,maxDiff)
[H,W] = size(phase);
depth = nan(H,W,'single');
recovered = false(H,W);
calibratedCount = 0;
uniqueCount = 0;
L = info.cycleRangeRad;
margin = info.phaseSearchMargin;
for first = 1:blockCols:W
    cols = first:min(first+blockCols-1,W);
    query = mask(:,cols);
    if ~any(query(:)), continue; end
    modelCols = max(1,first-maxGap):min(W,cols(end)+maxGap);
    offset = first-modelCols(1);
    modelMask = cal.valid_mask(1:H,modelCols);
    if ~any(modelMask(:)), continue; end
    coreMask = modelMask(:,offset+(1:numel(cols)));
    model = struct('pmin',cal.phase_min(1:H,modelCols),'pmax',cal.phase_max(1:H,modelCols), ...
        'center',cal.phase_center(1:H,modelCols),'scale',cal.phase_scale(1:H,modelCols), ...
        'zmin',cal.depth_min(1:H,modelCols),'zmax',cal.depth_max(1:H,modelCols), ...
        'coeffs',reshape(cal.coeffs_map(1:H,modelCols,1:info.polyOrder+1),[],info.polyOrder+1));
    blockPhase = double(phase(:,cols));
    ids = find(query & coreMask);
    [z,unique] = evaluateDepth(blockPhase(ids),ids+H*offset,model,L,margin,tolerance);
    calibratedCount = calibratedCount + numel(ids);
    uniqueCount = uniqueCount + nnz(unique);
    blockDepth = nan(size(query),'single');
    blockDepth(ids) = single(z);
    if maxGap>0
        [ids,z] = recoverCalibration(blockPhase,find(query & ~coreMask),modelMask,offset,model, ...
            L,margin,tolerance,maxGap,maxDiff);
        blockDepth(ids) = single(z);
        blockRecovered = false(size(query));
        blockRecovered(ids) = true;
        recovered(:,cols) = blockRecovered;
    end
    depth(:,cols) = blockDepth;
end
end

function [phase,depthPrior] = proposePhaseRecovery(cyclic,depth,wrapped,white,L,maxGap)
phase = nan(size(depth),'single');
depthPrior = nan(size(depth),'single');
for row = 1:size(depth,1)
    if ~any(isfinite(wrapped(row,:))), continue; end
    cols = find(isfinite(depth(row,:)));
    if numel(cols)<4, continue; end
    z = double(depth(row,cols));
    p = double(cyclic(row,cols));
    gap = diff(cols);
    dp = mod(diff(p)+L/2,L)-L/2;
    slope = dp./gap;
    dz = abs(diff(z));
    anchor = gap<=3 & abs(slope)<=0.45 & dz<=0.4;
    candidates = find(gap(2:end-1)>=2 & gap(2:end-1)<=maxGap+1 & dz(2:end-1)<=0.8 & ...
        anchor(1:end-2) & anchor(3:end))+1;
    for i = candidates
        x = cols(i)+1:cols(i+1)-1;
        w = double(wrapped(row,x));
        if ~any(isfinite(w)), continue; end
        edge = double(white(row,cols(i:i+1)));
        g = double(white(row,x));
        if abs(diff(edge))>24 || any(g<max(20,min(edge)-18) | g>max(edge)+18), continue; end
        % 在同一循环分支上，从两端独立预测目标周期号。
        left = p(i)+slope(i-1)*(x-cols(i));
        right = p(i)+dp(i)+slope(i+1)*(x-cols(i+1));
        kLeft = round((left-w)/(2*pi));
        kRight = round((right-w)/(2*pi));
        lifted = w+2*pi*kLeft;
        keep = kLeft==kRight & abs(lifted-left)<=0.65 & abs(lifted-right)<=0.65;
        phase(row,x(keep)) = single(mod(lifted(keep),L));
        depthPrior(row,x(keep)) = single(z(i)+(z(i+1)-z(i))*(x(keep)-cols(i))/gap(i));
    end
end
end

function [z,unique] = evaluateDepth(phase,ids,model,L,margin,tolerance)
mLo = ceil((double(model.pmin(ids))-margin-phase)/L);
mHi = floor((double(model.pmax(ids))+margin-phase)/L);
unique = isfinite(mLo) & mLo==mHi;
s = (phase+L*mLo-double(model.center(ids)))./double(model.scale(ids));
z = double(model.coeffs(ids,1));
for k = 2:size(model.coeffs,2)
    z = z.*s+double(model.coeffs(ids,k));
end
valid = unique & isfinite(z) & z>0 & ...
    z>=double(model.zmin(ids))-tolerance & z<=double(model.zmax(ids))+tolerance;
z(~valid) = NaN;
end

function [ids,z] = recoverCalibration(phase,ids,modelMask,offset,model,L,margin,tolerance,maxGap,maxDiff)
z = zeros(0,1);
if isempty(ids), return; end
[H,W] = size(modelMask);
cols = 1:W;
left = cummax(double(modelMask).*cols,2);
right = fliplr(cummin(fliplr(cols+double(~modelMask)*(W+1)),2));
modelIds = ids+H*offset;
lo = left(modelIds);
hi = right(modelIds);
keep = lo>=1 & hi<=W & hi-lo-1<=maxGap;
ids = ids(keep);
lo = lo(keep);
hi = hi(keep);
[row,col] = ind2sub(size(phase),ids);
leftIds = sub2ind([H,W],row,lo);
rightIds = sub2ind([H,W],row,hi);
zLeft = evaluateDepth(phase(ids),leftIds,model,L,margin,tolerance);
zRight = evaluateDepth(phase(ids),rightIds,model,L,margin,tolerance);
keep = abs(zRight-zLeft)<=maxDiff;
fraction = (col(keep)+offset-lo(keep))./(hi(keep)-lo(keep));
z = zLeft(keep)+fraction.*(zRight(keep)-zLeft(keep));
ids = ids(keep);
end

function xyz = projectDepth(col,row,z,K,cameraParams)
% 相机坐标 X 向右、Y 向下、Z 向前，单位 mm。
pixels = undistort_t16_pixels([col,row],cameraParams);
rays = K\[pixels';ones(1,numel(z))];
xyz = (rays.*(z'./rays(3,:)))';
end

function filled = fillPreviewGaps(depth,measured,phaseValid,white,maxGap,maxDepthStep)
% 仅用同一行的实测点跨越短缝，插值点不作为下一次的端点。
filled = nan(size(depth),'single');
if maxGap==0, return; end
for row = 1:size(depth,1)
    cols = find(measured(row,:));
    if numel(cols)<4, continue; end
    z = depth(row,cols);
    gaps = diff(cols)-1;
    candidates = find(gaps(2:end-1)>=1 & gaps(2:end-1)<=maxGap & ...
        gaps(1:end-2)<=3 & gaps(3:end)<=3 & ...
        abs(diff(z(2:end-1)))<=maxDepthStep & ...
        abs(diff(z(1:end-2)))<=maxDepthStep/2 & abs(diff(z(3:end)))<=maxDepthStep/2)+1;
    for i = candidates
        gapCols = cols(i)+1:cols(i+1)-1;
        edgeGray = double(white(row,cols(i:i+1)));
        gapGray = double(white(row,gapCols));
        % 保留暗区和灰度突变处的空洞。
        if abs(diff(edgeGray))>24 || any(gapGray<max(20,min(edgeGray)-18) | gapGray>max(edgeGray)+18) || ...
                nnz(phaseValid(row,gapCols))<ceil(numel(gapCols)/2)
            continue;
        end
        fraction = (gapCols-cols(i))/(cols(i+1)-cols(i));
        filled(row,gapCols) = z(i)+(z(i+1)-z(i))*fraction;
    end
end
end
