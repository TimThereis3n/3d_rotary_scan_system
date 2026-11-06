if ~exist('calibrationRequest','var')
    clear;
    clc;
end

%% 1. 参数：棋盘格平面提供深度真值，不使用Z编号作为距离
scriptDir = fileparts(mfilename('fullpath'));
inputRoot = fullfile(scriptDir, '..', 'image_saved','depth_phase_calibration');
outputDir = fullfile(scriptDir, 'depth_results', ['calibration_', char(datetime('now','Format','yyyyMMdd_HHmmss_SSS'))]);
cameraParamsFile = fullfile(scriptDir, '..', '..', 'reconstruction_matlab', 'cameraParams.mat');
boardImageName = '18.bmp';         % 每组同姿态棋盘照片
squareSizeMM = [250/13,192.5/10];     % 棋盘格单格边长，mm；整板实测250×192.5mm，13×10格
% 也可指定[纸张横向,纵向]实测格距；本批纸张横向在照片中近水平。
innerCorners = [12,9];               % 完整棋盘内角点，允许转置
allowPartialBoard = true;            % 允许部分棋盘，但尺寸不能超过真实棋盘
minBoardCorners = 36;
boardMarginMM = 0;                  % 内角点矩形内缩，mm
boardCoverageROI = [480,100,3850,2800]; % 所有棋盘共同覆盖的相机像素 [左,上,右,下]，[]用角点范围
maxReprojectionRMSE = 11;            % 棋盘外参重投影误差上限，pixel
excludedGroupNumbers = [];          % 不参与标定的Z编号，例如[0,1]

period = 16;
nGray = 4;
polyOrder = 2;                       % 相位归一化后二次拟合Z
minSamples = 8;                      % 每个像素至少8个有效标定平面
blockRows = 16;                      % 分块拟合，控制内存
minPhaseSpan = 0.5;                  % 最小有效相位跨度，rad
maxFitRMSEMM = 2;                    % 拟合样本RMSE，不等于独立测量精度
phaseDepthDirection = -1;            % 当前系统：相机Z增大，相位减小；反向系统设+1
maxAdjacentDepthGapMM = 20;          % 相邻有效平面Z差过大时不连接循环相位
maxPhaseStepRad = 8*pi;              % 相邻有效样本最大相位变化，必须小于循环范围的一半
phaseNoiseTolerance = 0.05;          % 允许的微小非单调相位变化，rad
phaseSearchMargin = 0.05;            % 后续深度查询的相位范围余量，rad

% 与dephase_once的相机模式保持相同门限。
phaseOptions.minModulation = 8;
phaseOptions.minContrast = 20;
phaseOptions.grayConfidence = 0.05;
phaseOptions.saturationValue = 245;
phaseOptions.opticalQuality = true;
phaseOptions.minNormalizedModulation = 0.20;
phaseOptions.maxFourStepClosure = 0.20;
phaseOptions.phaseWrapGuard = 0.02;
showDiagnostics = true;
runSelfTest = false;                 % true只跑合成回归，不读相机/棋盘数据
phaseCacheRoot = '';                 % 空为重新解码；非空复用同参数标定相位缓存

if exist('calibrationRequest','var')
    allowed = {'inputRoot','outputDir','squareSizeMM','showDiagnostics','runSelfTest','phaseCacheRoot','blockRows'};
    fields = fieldnames(calibrationRequest);
    for i = 1:numel(fields)
        name = fields{i}; assert(ismember(name,allowed),'未知标定参数：%s',name);
        eval([name,' = calibrationRequest.(name);']);
    end
    clear calibrationRequest;
end

% 假设：单像素相位随Z单调，采样足够密，完整工作范围小于一个循环范围。
% 仅凭循环图像无法证明没有漏掉整段；组间距和工作范围仍需受控。
% 结果使用逐像素局部分支，不是全局投影绝对相位，不能套用旧18帧后端。

%% 2. 检查数据，不覆盖已有标定
if runSelfTest
    selfTest();
    return;
end
validateattributes(nGray,{'numeric'},{'scalar','integer','>=',1,'<=',8});
validateattributes(period,{'numeric'},{'scalar','positive','finite'});
validateattributes(polyOrder,{'numeric'},{'scalar','integer','>=',1,'<=',2});
validateattributes(minSamples,{'numeric'},{'scalar','integer','>=',polyOrder+2});
validateattributes(blockRows,{'numeric'},{'scalar','integer','positive'});
validateattributes(squareSizeMM,{'numeric'},{'vector','finite','positive'});
assert(ismember(numel(squareSizeMM),[1,2]),'格距须为标量或横纵两个数。');
validateattributes(innerCorners,{'numeric'},{'vector','numel',2,'integer','>=',2});
innerCorners = double(innerCorners(:)');
cycleRange = 2*pi*2^nGray;
assert(ismember(phaseDepthDirection,[-1,1]), 'phaseDepthDirection必须是-1或+1。');
assert(maxPhaseStepRad>0 && maxPhaseStepRad<cycleRange/2, 'maxPhaseStepRad必须小于循环范围的一半。');
assert(maxAdjacentDepthGapMM>0 && phaseNoiseTolerance>=0 && phaseSearchMargin>=0);
assert(minPhaseSpan>0 && maxFitRMSEMM>0 && maxReprojectionRMSE>0 && boardMarginMM>=0);
assert(isfolder(inputRoot), '找不到输入目录：%s',inputRoot);
folders = dir(fullfile(inputRoot,'Z*'));
groupNames = {};
groupNumbers = [];
for i = 1:numel(folders)
    token = regexp(folders(i).name,'^Z(\d+)$','tokens','once');
    if folders(i).isdir && ~isempty(token)
        number = str2double(token{1});
        if ~ismember(number,excludedGroupNumbers)
            groupNames{end+1} = folders(i).name; %#ok<SAGROW>
            groupNumbers(end+1) = number; %#ok<SAGROW>
        end
    end
end
[groupNumbers,order] = sort(groupNumbers);
groupNames = groupNames(order);
numGroups = numel(groupNames);
assert(numGroups>=minSamples, 'T16Depth:NotEnoughGroups', ...
    '只有%d组标定图，至少需要%d组；Z编号不是距离，请拍摄多个棋盘平面。',numGroups,minSamples);
assert(isfile(cameraParamsFile), '找不到相机标定：%s',cameraParamsFile);
loaded = load(cameraParamsFile,'cameraParams');
assert(isfield(loaded,'cameraParams') && isa(loaded.cameraParams,'cameraParameters'), ...
    '相机标定文件中需要cameraParameters类型的cameraParams。');
cameraParams = loaded.cameraParams;
imageSize = double(cameraParams.ImageSize);
H = imageSize(1); W = imageSize(2);
if ~isempty(boardCoverageROI)
    validateattributes(boardCoverageROI,{'numeric'},{'vector','numel',4,'integer','positive','finite'});
    assert(boardCoverageROI(1)<boardCoverageROI(3) && boardCoverageROI(2)<boardCoverageROI(4) && ...
        boardCoverageROI(3)<=W && boardCoverageROI(4)<=H, 'boardCoverageROI超出相机画面或范围无效。');
end
K = double(cameraParams.IntrinsicMatrix');
names = patternNames(nGray);
for g = 1:numGroups
    folder = fullfile(inputRoot,groupNames{g});
    for name = [names,{boardImageName}]
        assert(isfile(fullfile(folder,name{1})), '缺少图像：%s',fullfile(folder,name{1}));
    end
end
assert(~isfolder(outputDir) && ~isfile(outputDir), '输出目录已存在，拒绝覆盖：%s',outputDir);
mkdir(outputDir);
cacheDir = fullfile(outputDir,'phase_cache');
if isempty(phaseCacheRoot), mkdir(cacheDir); end

%% 3. 各组棋盘位姿与循环相位
R_all = nan(3,3,numGroups);
t_all = nan(numGroups,3);
bounds_all = nan(numGroups,4);
reprojectionRMSE = nan(numGroups,1);
cornerCount = zeros(numGroups,1);
phaseValidRatio = zeros(numGroups,1);
cacheFiles = cell(numGroups,1);
for g = 1:numGroups
    folder = fullfile(inputRoot,groupNames{g});
    fprintf('[%d/%d] %s：棋盘位姿与循环相位\n',g,numGroups,groupNames{g});
    board = readImage(fullfile(folder,boardImageName),H,W);
    [R,t,bounds,error,count] = boardPose(board,cameraParams,squareSizeMM,innerCorners, ...
        allowPartialBoard,minBoardCorners,boardMarginMM);
    assert(error<=maxReprojectionRMSE, '%s棋盘重投影RMSE %.3f超过%.3f pixel。', ...
        groupNames{g},error,maxReprojectionRMSE);
    R_all(:,:,g) = R;
    t_all(g,:) = t;
    bounds_all(g,:) = bounds;
    reprojectionRMSE(g) = error;
    cornerCount(g) = count;
    if isempty(phaseCacheRoot)
        [phase,validMask] = decode_t16_cyclic(folder,H,W,nGray,phaseOptions);
        phaseValidRatio(g) = nnz(validMask)/(H*W);
        cacheFiles{g} = fullfile(cacheDir,[groupNames{g},'_cyclic.mat']);
        save(cacheFiles{g},'phase','-v7.3');
    else
        cacheFiles{g} = fullfile(phaseCacheRoot,[groupNames{g},'_cyclic.mat']);
        cached = load(cacheFiles{g},'phase'); phase = cached.phase; clear cached;
        assert(isequal(size(phase),[H,W]),'缓存相位尺寸不匹配。');
        phaseValidRatio(g) = nnz(isfinite(phase))/(H*W);
    end
    fprintf('  角点%d；重投影RMSE %.3f pixel；循环相位有效率 %.2f%%\n', ...
        count,error,100*phaseValidRatio(g));
    clear phase validMask board;
end
quality = table(groupNumbers(:),string(groupNames(:)),cornerCount,reprojectionRMSE, ...
    t_all(:,3),phaseValidRatio,'VariableNames', ...
    {'ZIndex','Group','CornerCount','ReprojectionRMSE_px','BoardOriginCameraZ_mm','PhaseValidRatio'});
writetable(quality,fullfile(outputDir,'calibration_groups.csv'));

%% 4. 新建独立的循环相位深度映射
info = struct('format','pst16_cyclic_depth_v1','completed',false,'imageSize',[H,W], ...
    'period',period,'grayBits',nGray,'cycleRangeRad',cycleRange,'polyOrder',polyOrder, ...
    'phaseUnit','rad','depthUnit','mm','depthDefinition','Camera optical-axis Z', ...
    'phaseReference','Per-pixel local branch; NOT global projector absolute phase', ...
    'model','s=(phase-phase_center)/phase_scale; Z=polyval(coeffs,s)', ...
    'coefficientOrder','Descending powers','groupNames',{groupNames}, ...
    'groupNumbers',groupNumbers,'cameraParamsFile',cameraParamsFile,'boardImageName',boardImageName, ...
    'squareSizeMM',squareSizeMM,'innerCorners',innerCorners,'boardCoverageROI',boardCoverageROI, ...
    'minSamples',minSamples, ...
    'minPhaseSpan',minPhaseSpan,'maxFitRMSEMM',maxFitRMSEMM,'phaseOptions',phaseOptions, ...
    'phaseDepthDirection',phaseDepthDirection,'maxAdjacentDepthGapMM',maxAdjacentDepthGapMM, ...
    'maxPhaseStepRad',maxPhaseStepRad,'phaseNoiseTolerance',phaseNoiseTolerance, ...
    'phaseSearchMargin',phaseSearchMargin,'fitRMSEDefinition','Training residual; not independent accuracy');
info.poseConvention = 'Undistorted corners for extrinsics; distorted reprojection with fixed-intrinsic R/t refinement';
info.phaseCacheFiles = cacheFiles;
info.queryRule = 'mLo=ceil((phase_min-margin-phi)/L); mHi=floor((phase_max+margin-phi)/L); accept only mLo==mHi; phase=phi+L*mLo';
resultFile = fullfile(outputDir,'depth_calibration_t16_cyclic.mat');
save(resultFile,'info','cameraParams','R_all','t_all','bounds_all','reprojectionRMSE','-v7.3');
out = matfile(resultFile,'Writable',true);
out.coeffs_map(H,W,polyOrder+1) = single(NaN);
out.phase_center(H,W) = single(NaN);
out.phase_scale(H,W) = single(NaN);
out.phase_min(H,W) = single(NaN);
out.phase_max(H,W) = single(NaN);
out.depth_min(H,W) = single(NaN);
out.depth_max(H,W) = single(NaN);
out.fit_rmse(H,W) = single(NaN);
out.sample_count(H,W) = uint16(0);
out.valid_mask(H,W) = false;
readers = cellfun(@(file) matfile(file),cacheFiles,'UniformOutput',false);
validTotal = 0;
fitBounds = bounds_all;
if ~isempty(boardCoverageROI)
    % 覆盖范围由原图确认，已检测角点只用于求平面。
    fitBounds = repmat([-Inf,Inf,-Inf,Inf],numGroups,1);
end

%% 5. 射线与棋盘平面求交，再按每个像素的真实Z排序连接循环相位
for rowStart = 1:blockRows:H
    rows = rowStart:min(rowStart+blockRows-1,H);
    h = numel(rows); n = h*W;
    [u,v] = meshgrid(1:W,rows);
    inROI = true(n,1);
    if ~isempty(boardCoverageROI)
        inROI = u(:)>=boardCoverageROI(1) & u(:)<=boardCoverageROI(3) & ...
            v(:)>=boardCoverageROI(2) & v(:)<=boardCoverageROI(4);
    end
    points = undistort_t16_pixels([u(:),v(:)],cameraParams);
    rays = K\[points';ones(1,n)];
    rays = rays./rays(3,:);
    P = nan(n,numGroups,'single');
    Z = nan(n,numGroups,'single');
    for g = 1:numGroups
        block = readers{g}.phase(rows,1:W);
        [depth,inside] = planeDepth(rays,R_all(:,:,g),t_all(g,:),fitBounds(g,:));
        keep = isfinite(block(:)) & inside & inROI;
        P(keep,g) = block(keep);
        Z(keep,g) = single(depth(keep));
    end
    [phaseLocal,connected] = connectCyclic(P,Z,cycleRange,phaseDepthDirection, ...
        maxAdjacentDepthGapMM,maxPhaseStepRad,phaseNoiseTolerance);
    [C,mu,scale,pmin,pmax,rmse,count,valid] = fitBlock(phaseLocal,Z,polyOrder,minSamples,minPhaseSpan,maxFitRMSEMM);
    % 保证整个允许范围只对应一个循环分支，并检查拟合深度单调性。
    lowDerivative = polynomialDerivative(C,-ones(n,1))./double(scale);
    highDerivative = polynomialDerivative(C,ones(n,1))./double(scale);
    valid = valid & connected & double(pmax-pmin)+2*phaseSearchMargin<cycleRange & ...
        phaseDepthDirection*lowDerivative>0 & phaseDepthDirection*highDerivative>0;
    C(~valid,:) = NaN; mu(~valid) = NaN; scale(~valid) = NaN;
    pmin(~valid) = NaN; pmax(~valid) = NaN; rmse(~valid) = NaN;
    zmin = min(Z,[],2,'omitnan'); zmax = max(Z,[],2,'omitnan');
    zmin(~valid) = NaN; zmax(~valid) = NaN;
    out.coeffs_map(rows,1:W,1:polyOrder+1) = reshape(C,h,W,polyOrder+1);
    out.phase_center(rows,1:W) = reshape(mu,h,W);
    out.phase_scale(rows,1:W) = reshape(scale,h,W);
    out.phase_min(rows,1:W) = reshape(pmin,h,W);
    out.phase_max(rows,1:W) = reshape(pmax,h,W);
    out.depth_min(rows,1:W) = reshape(zmin,h,W);
    out.depth_max(rows,1:W) = reshape(zmax,h,W);
    out.fit_rmse(rows,1:W) = reshape(rmse,h,W);
    out.sample_count(rows,1:W) = reshape(count,h,W);
    out.valid_mask(rows,1:W) = reshape(valid,h,W);
    validTotal = validTotal+nnz(valid);
    if mod(ceil(rowStart/blockRows),10)==0 || rows(end)==H
        fprintf('拟合进度 %d/%d行；累计有效 %d 像素\n',rows(end),H,validTotal);
    end
end
info.validPixelCount = validTotal;
info.validPixelRatio = validTotal/(H*W);
info.completed = validTotal>0;
out.info = info;
assert(info.completed, '没有有效映射。请检查棋盘位姿、相位方向、采样间隔和循环范围。');
if showDiagnostics
    stride = max(1,ceil(max(H,W)/1200));
    mask = out.valid_mask(1:stride:H,1:stride:W);
    errorMap = out.fit_rmse(1:stride:H,1:stride:W);
    sampleMap = out.sample_count(1:stride:H,1:stride:W);
    fig = figure('Name','T16 cyclic depth calibration','Color','w','Position',[100 100 1200 450]);
    tiledlayout(fig,1,3,'Padding','compact');
    nexttile; imagesc(mask); axis image; colorbar; title('Valid mapping');
    nexttile; imagesc(errorMap); axis image; colorbar; title('Training RMSE (mm)');
    nexttile; imagesc(sampleMap); axis image; colorbar; title('Calibration sample count');
    exportgraphics(fig,fullfile(outputDir,'calibration_quality.png'),'Resolution',120);
end
clear readers out;
fprintf('标定完成：有效像素 %.2f%%。\n%s\n',100*info.validPixelRatio,resultFile);

%% 本地函数
function names = patternNames(nGray)
names = [{'Black.bmp','White.bmp'}, ...
    arrayfun(@(i) sprintf('GC%d.bmp',i),1:nGray,'UniformOutput',false), ...
    arrayfun(@(i) sprintf('GC%d_inv.bmp',i),1:nGray,'UniformOutput',false), ...
    arrayfun(@(i) sprintf('PS%d.bmp',i),1:4,'UniformOutput',false)];
end

function image = readImage(path,H,W)
raw = imread(path);
if ndims(raw)==3, raw = rgb2gray(raw); end
assert(isa(raw,'uint8') && isequal(size(raw),[H,W]), '图像必须是与相机标定同尺寸的8位图：%s',path);
image = double(raw);
end

function [R,t,bounds,error,count] = boardPose(board,cameraParams,squareSize,innerCorners,allowPartial,minCorners,margin)
[points,boardSize] = detectCheckerboardPoints(uint8(board),'PartialDetections',false);
expected = innerCorners+1;
plausible = @(size) numel(size)==2 && (all(size<=expected) || all(size<=fliplr(expected))) && all(size>=3);
if (isempty(points) || ~plausible(boardSize)) && allowPartial
    [points,boardSize] = detectCheckerboardPoints(uint8(board),'PartialDetections',true);
end
assert(~isempty(points) && plausible(boardSize), '未检测到合法棋盘；检查boardImageName、棋盘尺寸和清晰度。');
world = generateCheckerboardPoints(boardSize,1);
keep = all(isfinite(points),2);
count = nnz(keep);
assert(count>=minCorners, '棋盘角点只有%d个，少于%d。',count,minCorners);
points = points(keep,:); world = world(keep,:);
[world,~] = checkerboard_world_t16(points,world,squareSize);
[R,t,error] = refine_t16_board_pose(points,world,cameraParams);
cameraPoints = [world,zeros(count,1)]*R+t;
assert(all(cameraPoints(:,3)>0), '棋盘位姿位于相机后方。');
projected = worldToImage(cameraParams,R,t,[world,zeros(count,1)],'ApplyDistortion',true);
error = sqrt(mean(sum((projected-points).^2,2)));
bounds = [min(world(:,1))+margin,max(world(:,1))-margin,min(world(:,2))+margin,max(world(:,2))-margin];
assert(bounds(1)<bounds(2) && bounds(3)<bounds(4), 'boardMarginMM过大。');
end

function [depth,inside] = planeDepth(rays,R,t,bounds)
% MATLAB行向量约定：Xcamera=Xworld*R+t。
normal = R(3,:)';
denominator = normal'*rays;
depth = (t*normal)./denominator;
world = (rays.*depth-t')'*R';
inside = isfinite(depth(:)) & depth(:)>0 & abs(denominator(:))>1e-10 & ...
    world(:,1)>=bounds(1) & world(:,1)<=bounds(2) & world(:,2)>=bounds(3) & world(:,2)<=bounds(4);
depth = depth(:);
end

function [local,connected] = connectCyclic(P,Z,L,direction,maxGap,maxStep,noise)
good = isfinite(P) & isfinite(Z) & Z>0;
sortedZ = double(Z); sortedZ(~good) = Inf;
[sortedZ,index] = sort(sortedZ,2);
n = size(P,1); groups = size(P,2);
indices = (1:n)'+(index-1)*n;
sortedP = double(P(indices));
sortedP(~isfinite(sortedZ)) = NaN;
unwrapped = nan(n,groups);
unwrapped(:,1) = sortedP(:,1);
connected = true(n,1);
for g = 2:groups
    pair = isfinite(sortedP(:,g-1)) & isfinite(sortedP(:,g));
    step = mod(sortedP(:,g)-sortedP(:,g-1)+L/2,L)-L/2;
    gap = sortedZ(:,g)-sortedZ(:,g-1);
    connected = connected & (~pair | (gap>0 & gap<=maxGap & abs(step)<=maxStep & direction*step>=-noise));
    unwrapped(:,g) = unwrapped(:,g-1)+step;
end
local = nan(size(P),'single');
local(indices) = single(unwrapped);
local(~good) = NaN;
local(~connected,:) = NaN;
end

function derivative = polynomialDerivative(C,x)
degree = size(C,2)-1;
derivative = double(C(:,1))*degree;
for i = 2:degree
    derivative = derivative.*x+double(C(:,i))*(degree-i+1);
end
end

function [C,mu,scale,pmin,pmax,rmse,count,valid] = fitBlock(P,Z,degree,minSamples,minSpan,maxRmse)
[n,groups] = size(P); m = degree+1;
good = isfinite(P) & isfinite(Z);
count = uint16(sum(good,2));
temp = double(P); temp(~good) = Inf; pmin = min(temp,[],2);
temp = double(P); temp(~good) = -Inf; pmax = max(temp,[],2);
mu = (pmin+pmax)/2; scale = (pmax-pmin)/2;
valid = double(count)>=minSamples & isfinite(scale) & 2*scale>=minSpan;
mu(~valid) = 0; scale(~valid) = 1;
temp = double(Z); temp(~good) = 0;
zmean = sum(temp,2)./max(double(count),1);
A = zeros(n,m,m); b = zeros(n,m);
for g = 1:groups
    ok = good(:,g);
    s = (double(P(:,g))-mu)./scale; s(~ok) = 0;
    y = double(Z(:,g))-zmean; y(~ok) = 0;
    powers = ones(n,2*degree+1);
    for j = 2:2*degree+1, powers(:,j) = powers(:,j-1).*s; end
    powers(~ok,:) = 0;
    for i = 1:m
        b(:,i) = b(:,i)+powers(:,i).*y;
        for j = 1:m, A(:,i,j) = A(:,i,j)+powers(:,i+j-1); end
    end
end
L = zeros(n,m,m);
for i = 1:m
    for j = 1:i
        value = A(:,i,j);
        for k = 1:j-1, value = value-L(:,i,k).*L(:,j,k); end
        if i==j
            stable = isfinite(value) & value>1e-10*max(A(:,i,i),1);
            valid = valid & stable; value(~stable) = 1;
            L(:,i,j) = sqrt(value);
        else
            L(:,i,j) = value./L(:,j,j);
        end
    end
end
y = zeros(n,m); c = zeros(n,m);
for i = 1:m
    value = b(:,i);
    for j = 1:i-1, value = value-L(:,i,j).*y(:,j); end
    y(:,i) = value./L(:,i,i);
end
for i = m:-1:1
    value = y(:,i);
    for j = i+1:m, value = value-L(:,j,i).*c(:,j); end
    c(:,i) = value./L(:,i,i);
end
c(:,1) = c(:,1)+zmean;
C = single(c(:,end:-1:1)); mu = single(mu); scale = single(scale);
errorSum = zeros(n,1);
for g = 1:groups
    s = (double(P(:,g))-double(mu))./double(scale);
    prediction = double(C(:,1));
    for j = 2:m, prediction = prediction.*s+double(C(:,j)); end
    residual = prediction-double(Z(:,g)); residual(~good(:,g)) = 0;
    errorSum = errorSum+residual.^2;
end
rmse = single(sqrt(errorSum./max(double(count),1)));
valid = valid & all(isfinite(C),2) & isfinite(rmse) & rmse<=maxRmse;
pmin = single(pmin); pmax = single(pmax);
C(~valid,:) = NaN; mu(~valid) = NaN; scale(~valid) = NaN;
pmin(~valid) = NaN; pmax(~valid) = NaN; rmse(~valid) = NaN;
end

function selfTest()
% 解析几何与解析深度模型，不依赖实拍数据。
theta = 0.2;
R = [cos(theta),0,sin(theta);0,1,0;-sin(theta),0,cos(theta)];
t = [10,20,400]; rays = [0,0.1,-0.1;0,0.05,0.02;1,1,1];
[z,inside] = planeDepth(rays,R,t,[-1000,1000,-1000,1000]);
normal = R(3,:)';
assert(all(inside) && max(abs(normal'*(rays.*z')-t*normal))<1e-10);
L = 32*pi;
trueP = 130-(0:9)*7;
trueZ = 500-1.2*trueP+0.001*trueP.^2;
shuffle = [4,1,9,2,8,5,10,3,7,6];
P = single(repmat(mod(trueP(shuffle),L),3,1));
Z = single(repmat(trueZ(shuffle),3,1));
P(2,2) = NaN; Z(2,2) = NaN;
[local,connected] = connectCyclic(P,Z,L,-1,20,8*pi,0.05);
[C,mu,scale,pmin,pmax,rmse,count,valid] = fitBlock(local,Z,2,8,0.5,0.01);
assert(all(connected & valid) && count(2)==9 && max(rmse)<0.001);
heldPhase = 95; heldDepth = 500-1.2*heldPhase+0.001*heldPhase^2;
for pixel = 1:3
    cyclic = mod(heldPhase,L);
    mLo = ceil((double(pmin(pixel))-0.05-cyclic)/L);
    mHi = floor((double(pmax(pixel))+0.05-cyclic)/L);
    assert(mLo==mHi);
    prediction = polyval(double(C(pixel,:)),(cyclic+L*mLo-double(mu(pixel)))/double(scale(pixel)));
    assert(abs(prediction-heldDepth)<0.001);
end
[~,connected] = connectCyclic(P,Z,L,1,20,8*pi,0.05);
assert(~any(connected), '相位方向错误必须拒绝。');
badZ = Z; badZ(:,shuffle==10) = badZ(:,shuffle==10)+100;
[~,connected] = connectCyclic(P,badZ,L,-1,20,8*pi,0.05);
assert(~any(connected), '过大的深度间隔必须拒绝。');
fprintf('合成回归通过：倾斜平面、无序深度组、循环跨段、缺测、独立查询和异常拒绝。\n');
end
