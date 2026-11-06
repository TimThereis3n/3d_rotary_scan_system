clear;
clc;

%% 1. 参数：四步相移 + 整周期循环互补Gray码
scriptDir = fileparts(mfilename('fullpath'));
inputDir = fullfile(scriptDir, '..', 'image_saved', 'group0');
outputDir = fullfile(scriptDir, 'results', ['dephase_', char(datetime('now', 'Format', 'yyyyMMdd_HHmmss_SSS'))]);

period = 16;                        % 正弦周期，投影像素
nGray = 4;                          % GC1最高位，GCn最低位，支持1~8位
inputIsProjectionPattern = false;    % 投影原图true；相机照片false
minModulation = 8;                   % 四步相移幅值下限
minContrast = 20;                    % White-Black对比度下限
grayConfidence = 0.05;               % 互补差值的一半须大于此比例的对比度
saturationValue = 250;               % 相机图启用饱和剔除；投影原图允许255
opticalQuality = true;               % 是否启用调制度与四步闭合门限
minNormalizedModulation = 0.20;
maxFourStepClosure = 0.20;
phaseWrapGuard = 0.02;               % 跨周边界保护宽度，rad；0仅供诊断
saveResults = true;                  % 保存MAT、相位PNG、掩膜与摘要
showDiagnostics = true;              % 显示诊断图；保存结果时同时导出PNG

% 文件名：Black/White.bmp、PS1~4.bmp、GC1~n.bmp、GC1~n_inv.bmp。
% 当前编码r=mod(floor(x/period),2^nGray)，不是旧版半周期编码。
% 输出为循环相位；缺少标定约束时，不计算完整绝对相位或深度。

%% 2. 检查输入与参数
validateattributes(period, {'numeric'}, {'scalar','finite','positive'});
validateattributes(nGray, {'numeric'}, {'scalar','integer','>=',1,'<=',8});
validateattributes(minModulation, {'numeric'}, {'scalar','finite','nonnegative'});
validateattributes(minContrast, {'numeric'}, {'scalar','finite','positive'});
validateattributes(grayConfidence, {'numeric'}, {'scalar','finite','>=',0,'<',0.5});
validateattributes(saturationValue, {'numeric'}, {'scalar','finite','>',0,'<=',255});
validateattributes(minNormalizedModulation, {'numeric'}, {'scalar','finite','nonnegative'});
validateattributes(maxFourStepClosure, {'numeric'}, {'scalar','finite','nonnegative'});
validateattributes(phaseWrapGuard, {'numeric'}, {'scalar','finite','>=',0,'<',pi});
removeSaturated = ~inputIsProjectionPattern;
cycleCount = 2^nGray;
cyclePhaseRange = 2*pi*cycleCount;
if ~isfolder(inputDir)
    error('找不到输入目录：%s', inputDir);
end
if saveResults && (isfolder(outputDir) || isfile(outputDir))
    error('输出路径已存在，拒绝覆盖：%s', outputDir);
end
names = [{'Black.bmp','White.bmp'}, ...
    arrayfun(@(i) sprintf('GC%d.bmp',i), 1:nGray, 'UniformOutput',false), ...
    arrayfun(@(i) sprintf('GC%d_inv.bmp',i), 1:nGray, 'UniformOutput',false), ...
    arrayfun(@(i) sprintf('PS%d.bmp',i), 1:4, 'UniformOutput',false)];
for i = 1:numel(names)
    if ~isfile(fullfile(inputDir,names{i}))
        error('缺少图像：%s', fullfile(inputDir,names{i}));
    end
end

%% 3. 四步相移：包裹相位、幅值和闭合残差
I1 = readGrayDouble(fullfile(inputDir,'PS1.bmp'), []);
[H,W] = size(I1);
I2 = readGrayDouble(fullfile(inputDir,'PS2.bmp'), [H,W]);
I3 = readGrayDouble(fullfile(inputDir,'PS3.bmp'), [H,W]);
I4 = readGrayDouble(fullfile(inputDir,'PS4.bmp'), [H,W]);
numerator = I4-I2;
denominator = I1-I3;
wrappedPhaseRaw = mod(atan2(numerator,denominator), 2*pi);
modulation = 0.5*hypot(numerator,denominator);
meanIntensity = (I1+I2+I3+I4)/4;
fourStepClosure = abs(I1+I3-I2-I4)./max(4*modulation,1);
phaseSaturationMask = true(H,W);
if removeSaturated
    phaseSaturationMask = I1<saturationValue & I2<saturationValue & ...
        I3<saturationValue & I4<saturationValue;
end
wrappedValidMask = modulation>=minModulation & modulation>0 & phaseSaturationMask;
clear I1 I2 I3 I4 numerator denominator;

%% 4. 黑白参考与循环Gray编号
blackImage = readGrayDouble(fullfile(inputDir,'Black.bmp'), [H,W]);
whiteImage = readGrayDouble(fullfile(inputDir,'White.bmp'), [H,W]);
contrast = whiteImage-blackImage;
contrastMask = contrast>=minContrast;
referenceSaturationMask = true(H,W);
if removeSaturated
    referenceSaturationMask = blackImage<saturationValue & whiteImage<saturationValue;
end
normalizedModulation = 2*modulation./max(contrast,1);
binaryBit = false(H,W);
cycleIndexRaw = zeros(H,W,'uint8');
grayMargin = inf(H,W);
grayFailureBits = zeros(H,W,'uint8');
graySaturationMask = true(H,W);
for i = 1:nGray
    grayImage = readGrayDouble(fullfile(inputDir,sprintf('GC%d.bmp',i)), [H,W]);
    inverseImage = readGrayDouble(fullfile(inputDir,sprintf('GC%d_inv.bmp',i)), [H,W]);
    difference = grayImage-inverseImage;
    margin = 0.5*abs(difference);
    grayMargin = min(grayMargin,margin);
    failed = margin<=grayConfidence.*max(contrast,0);
    grayFailureBits = bitor(grayFailureBits,uint8(failed).*uint8(2^(i-1)));
    binaryBit = xor(binaryBit,difference>0);
    cycleIndexRaw = 2*cycleIndexRaw+uint8(binaryBit);
    if removeSaturated
        graySaturationMask = graySaturationMask & ...
            grayImage<saturationValue & inverseImage<saturationValue;
    end
end
grayConfidenceMask = grayFailureBits==0;
opticalQualityMask = true(H,W);
if opticalQuality
    opticalQualityMask = normalizedModulation>=minNormalizedModulation & ...
        fourStepClosure<=maxFourStepClosure;
end

%% 5. 循环相位与有效掩膜
% 整周期Gray跳变与相位跨周重合，量化也会造成错周；边界先标记剔除。
phaseWrapDistance = min(wrappedPhaseRaw,2*pi-wrappedPhaseRaw);
boundaryRiskMask = phaseWrapDistance<=phaseWrapGuard;
validMask = wrappedValidMask & contrastMask & referenceSaturationMask & ...
    graySaturationMask & grayConfidenceMask & opticalQualityMask & ~boundaryRiskMask;
cyclicPhaseRaw = wrappedPhaseRaw+2*pi*double(cycleIndexRaw);
wrappedPhase = wrappedPhaseRaw;
wrappedPhase(~wrappedValidMask) = NaN;
cyclicPhase = cyclicPhaseRaw;
cyclicPhase(~validMask) = NaN;
cycleIndex = double(cycleIndexRaw);
cycleIndex(~validMask) = NaN;

result = struct();
result.wrappedPhaseRaw = single(wrappedPhaseRaw);
result.wrappedPhase = single(wrappedPhase);
result.cycleIndexRaw = cycleIndexRaw;
result.cycleIndex = single(cycleIndex);
result.cyclicPhaseRaw = single(cyclicPhaseRaw);
result.cyclicPhase = single(cyclicPhase);
result.modulation = single(modulation);
result.meanIntensity = single(meanIntensity);
result.contrast = single(contrast);
result.normalizedModulation = single(normalizedModulation);
result.fourStepClosure = single(fourStepClosure);
result.grayMargin = single(grayMargin);
result.grayFailureBits = grayFailureBits;
result.wrappedValidMask = wrappedValidMask;
result.validMask = validMask;
result.boundaryRiskMask = boundaryRiskMask;
result.whiteImage = uint8(whiteImage);
result.info = struct('imageWidth',W,'imageHeight',H,'frameCount',numel(names), ...
    'period',period,'grayBits',nGray,'cycleCount',cycleCount,'phaseUnit','rad', ...
    'isAbsolutePhase',false,'inputDirectory',inputDir,'inputIsProjectionPattern',inputIsProjectionPattern);
result.info.parameters = struct('minModulation',minModulation,'minContrast',minContrast, ...
    'grayConfidence',grayConfidence,'removeSaturated',removeSaturated,'saturationValue',saturationValue, ...
    'opticalQuality',opticalQuality,'minNormalizedModulation',minNormalizedModulation, ...
    'maxFourStepClosure',maxFourStepClosure,'phaseWrapGuard',phaseWrapGuard);
result.info.phaseRelation = 'cyclicPhase=wrappedPhase+2*pi*r; absolute phase additionally needs 2*pi*cycleCount*m';
result.stats = struct('totalPixels',H*W,'wrappedValidPixels',nnz(wrappedValidMask), ...
    'grayConfidentPixels',nnz(grayConfidenceMask),'boundaryRiskPixels',nnz(boundaryRiskMask), ...
    'validPixels',nnz(validMask),'validRatio',nnz(validMask)/(H*W));

%% 6. 投影原图核对：相机照片不能使用投影列坐标作为真值
if inputIsProjectionPattern
    x = 0:W-1;
    expectedOrder = mod(floor(x/period),cycleCount);
    expectedPhase = mod(2*pi*x/period,cyclePhaseRange);
    orderError = double(cycleIndexRaw)-expectedOrder;
    phaseError = mod(double(result.cyclicPhase)-expectedPhase+cyclePhaseRange/2,cyclePhaseRange)-cyclePhaseRange/2;
    validError = abs(phaseError(validMask));
    assert(all(orderError(:)==0), '原图Gray编号不符合当前period和nGray设置。');
    assert(~isempty(validError), '没有有效像素，请检查输入和门限。');
    result.verification = struct('grayIndexMismatchPixels',nnz(orderError), ...
        'maxValidCyclicPhaseErrorRad',max(validError));
    fprintf('原图核对：Gray编号错误 %d；最大有效相位误差 %.8f rad。\n', ...
        nnz(orderError),max(validError));
end

%% 7. 保存结果：PNG中0为无效，其余按(raw16-1)/scale还原
if saveResults
    mkdir(outputDir);
    save(fullfile(outputDir,'phase_results.mat'),'result','-v7.3');
    imwrite(uint8(validMask)*255,fullfile(outputDir,'valid_mask.png'));
    imwrite(uint8(boundaryRiskMask)*255,fullfile(outputDir,'boundary_risk_mask.png'));
    imwrite(encodePhase(wrappedPhase,wrappedValidMask,10000),fullfile(outputDir,'wrapped_phase_raw16.png'));
    cyclicPngScale = min(100, floor(65534/cyclePhaseRange));
    imwrite(encodePhase(cyclicPhase,validMask,cyclicPngScale),fullfile(outputDir,'cyclic_phase_raw16.png'));
    summary = struct('info',result.info,'stats',result.stats, ...
        'pngEncoding','0 invalid; phase=(raw16-1)/scale', ...
        'wrappedPngScale',10000,'cyclicPngScale',cyclicPngScale);
    writeText(fullfile(outputDir,'summary.json'),jsonencode(summary,'PrettyPrint',true));
    fprintf('结果目录：%s\n',outputDir);
end

%% 8. 诊断图
if showDiagnostics
    fig = figure('Name','Cyclic Gray phase (NOT absolute)','Color','w','Position',[100 100 1300 720]);
    tiledlayout(fig,2,3,'Padding','compact');
    nexttile; imagesc(whiteImage); axis image; colorbar; title('White reference');
    nexttile; imagesc(wrappedPhase); axis image; colorbar; clim([0 2*pi]); title('Wrapped phase (rad)');
    nexttile; imagesc(cycleIndex); axis image; colorbar; clim([0 max(cycleCount-1,1)]); title('Cyclic Gray order');
    nexttile; imagesc(cyclicPhase); axis image; colorbar; clim([0 cyclePhaseRange]); title('Cyclic phase (rad)');
    nexttile; imagesc(validMask); axis image; colorbar; title('Valid cyclic phase mask');
    nexttile; imagesc(boundaryRiskMask); axis image; colorbar; title('Phase-wrap boundary risk');
    if saveResults
        exportgraphics(fig,fullfile(outputDir,'phase_diagnostics.png'),'Resolution',120);
    end
    if inputIsProjectionPattern
        fig = figure('Name','Original phase profile','Color','w','Position',[100 100 1200 650]);
        tiledlayout(fig,2,1,'Padding','compact');
        nexttile; plot(x,expectedPhase,'k-',x,double(result.cyclicPhase(1,:)),'r.');
        xlabel('Projector x (0-based)'); ylabel('Cyclic phase (rad)'); grid on;
        legend('Expected','Decoded valid samples');
        nexttile; plot(x,phaseError(1,:),'.');
        xlabel('Projector x (0-based)'); ylabel('Phase error (rad)'); grid on;
        if saveResults
            exportgraphics(fig,fullfile(outputDir,'original_phase_profile.png'),'Resolution',120);
        end
    end
end
fprintf('有效像素 %d / %d（%.2f%%）；边界风险 %d。\n',nnz(validMask),H*W,100*nnz(validMask)/(H*W),nnz(boundaryRiskMask));
fprintf('输出为模%d周循环相位，不是完整绝对相位。\n',cycleCount);

%% 本地函数
function image = readGrayDouble(path,expectedSize)
image = imread(path);
if ~isa(image,'uint8'), error('输入必须是8位BMP：%s',path); end
if ndims(image)==3, image = rgb2gray(image); end
if ~ismatrix(image) || (~isempty(expectedSize) && ~isequal(size(image),expectedSize))
    error('输入图像尺寸不一致：%s',path);
end
image = double(image);
end

function encoded = encodePhase(phase,mask,scale)
encoded = zeros(size(phase),'uint16');
encoded(mask) = uint16(round(phase(mask)*scale)+1);
end

function writeText(path,text)
file = fopen(path,'w','n','UTF-8');
if file<0, error('不能写入：%s',path); end
cleanup = onCleanup(@() fclose(file));
fprintf(file,'%s\n',text);
end
