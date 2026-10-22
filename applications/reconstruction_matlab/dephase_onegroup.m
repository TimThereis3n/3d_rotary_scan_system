clear;
clc;

%% ==================== 1. 路径与参数 ====================
scriptDir = fileparts(mfilename('fullpath'));

%默认目录
inputDir = fullfile(scriptDir, '../image_saved/group_1');

%物体目录
% inputDir = fullfile(scriptDir, '../image_saved/static_objects/board/board1');

%旋转台
% inputDir = fullfile(scriptDir, '../image_saved/rotary_scan/group_018');

outputDir = fullfile(scriptDir, 'onegroup_depth_result');
showDiagnostics = true;

if ~exist(outputDir, 'dir')
    mkdir(outputDir);
end

nGray = 6;

% 四步相移调制幅值阈值
% 图像为8位灰度时，建议初始取5~15
minModulation = 8; % 设为0仅用于诊断，非零噪声也可能通过

% 黑白参考图的最小对比度
% contrast = white - black
minContrast = 20;

% 格雷码可靠性阈值
% abs(GC - GC_inv)/2 > grayConfidence * contrast
% 使用差值的一半，保持与旧版中点阈值裕量相同的量纲和理想尺度
grayConfidence = 0.05;

% 只恢复单个不可靠码位的两个候选均给出相同周期的像素。
recoverGrayBoundary = true;
% 候选距 round 的半整数分界至少保留此相位余量，避免临界判定。
recoveryPhaseGuard = 0.05; % rad；不是测得的相位误差上界

% 是否剔除饱和像素
% 实拍开启；理想生成图案包含合法255时关闭
removeSaturated = true;
saturationValue = 245;

%% ==================== 2. 读取四步相移图像 ====================
I1 = readGrayDouble(fullfile(inputDir, 'PS1.bmp'));
I2 = readGrayDouble(fullfile(inputDir, 'PS2.bmp'));
I3 = readGrayDouble(fullfile(inputDir, 'PS3.bmp'));
I4 = readGrayDouble(fullfile(inputDir, 'PS4.bmp'));

[H, W] = size(I1);

assert(isequal(size(I2), [H, W]) && ...
       isequal(size(I3), [H, W]) && ...
       isequal(size(I4), [H, W]), ...
       '四步相移图像尺寸不一致。');

%% ==================== 3. 计算包裹相位 ====================
numerator = I4 - I2;
denominator = I1 - I3;

wrappedPhase = mod(atan2(numerator, denominator), 2*pi);

meanIntensity = (I1 + I2 + I3 + I4) / 4;
modulation = 0.5 * hypot(numerator, denominator);

modulationMask = modulation >= minModulation & modulation > 0;
phaseSaturationMask = true(H, W);
if removeSaturated
    phaseSaturationMask = I1 < saturationValue & I2 < saturationValue & ...
        I3 < saturationValue & I4 < saturationValue;
end
% 包裹相位只依赖四步相移，不受格雷码或参考图筛选影响。
wrappedValidMask = modulationMask & phaseSaturationMask;


%% ==================== 4. 读取黑白参考图 ====================
blackImage = readGrayDouble(fullfile(inputDir, 'black.bmp'));
whiteImage = readGrayDouble(fullfile(inputDir, 'white.bmp'));

assert(isequal(size(blackImage), [H, W]), ...
    'black.bmp尺寸与相移图像不一致。');

assert(isequal(size(whiteImage), [H, W]), ...
    'white.bmp尺寸与相移图像不一致。');

contrast = whiteImage - blackImage;

% 只用黑白对比度判断有效性
contrastMask = contrast >= minContrast;
referenceSaturationMask = true(H, W);
if removeSaturated
    referenceSaturationMask = blackImage < saturationValue & whiteImage < saturationValue;
end

grayMarginThreshold = grayConfidence .* contrast;


%% ==================== 5. 读取并解码互补格雷码 ====================
% GC1 为最高位，GC6 为最低位；GCi_inv 必须是对应 GCi 的逐像素反相图。
% 每对图案须使用一致的曝光、投影电流，且采集期间物体保持静止。
binaryBit = false(H, W);
halfPeriodIndex = zeros(H, W);
grayMargin = inf(H, W);
grayConfidenceMask = true(H, W);
graySaturationMask = true(H, W);
% 每一位标记对应码对不可靠，便于定位GC1~GC6，而不保存六张浮点图。
grayFailureBits = zeros(H, W, 'uint8');

for i = 1:nGray

    fileName = fullfile(inputDir, sprintf('GC%d.bmp', i));
    grayImage = readGrayDouble(fileName);
    inverseImage = readGrayDouble(fullfile(inputDir, sprintf('GC%d_inv.bmp', i)));

    assert(isequal(size(grayImage), [H, W]), ...
        'GC%d图像尺寸与其他图像不一致。', i);
    assert(isequal(size(inverseImage), [H, W]), ...
        'GC%d_inv图像尺寸与其他图像不一致。', i);

    grayDifference = grayImage - inverseImage;
    grayBit = grayDifference > 0;

% 等价于比较 GC 与当前互补对的中点；相等时标记码位不可靠。
    currentMargin = 0.5 * abs(grayDifference);
    grayMargin = min(grayMargin, currentMargin);

    % 当前码位与阈值太接近，判定不可靠
    pairMask = currentMargin > max(grayMarginThreshold, 0);
    grayConfidenceMask = grayConfidenceMask & pairMask;
    grayFailureBits = bitor(grayFailureBits, uint8(~pairMask) .* uint8(2^(i-1)));
    if removeSaturated
        graySaturationMask = graySaturationMask & ...
            grayImage < saturationValue & inverseImage < saturationValue;
    end

    % 格雷码转二进制
    binaryBit = xor(binaryBit, grayBit);

    % 累积六位二进制值
    halfPeriodIndex = ...
        halfPeriodIndex * 2 + double(binaryBit);

    clear grayImage inverseImage grayDifference grayBit currentMargin;
end


%% ==================== 6. 周期编号与绝对相位 ====================
% 六位格雷码对应64个半周期区域
% 每个区域对应一个完整周期的1/2
phaseFraction = wrappedPhase / (2*pi);

% 半周期编码区域中心，以完整条纹周期为单位
halfPeriodCenter = (halfPeriodIndex + 0.5) / 2;

% 使用格雷码和包裹相位共同确定周期编号k
k = round(halfPeriodCenter - phaseFraction);

% 一个格雷位翻转会翻转二进制解码中该位及所有更低位。
% 不使用邻域插值；仅在两个候选均确定同一 k 时恢复绝对相位。
baseValidMask = wrappedValidMask & contrastMask & ...
    referenceSaturationMask & graySaturationMask;
strictValidMask = baseValidMask & grayConfidenceMask;
recoveredMask = false(H, W);
if recoverGrayBoundary
    for i = 1:nGray
        candidatePixels = find(baseValidMask & grayFailureBits == uint8(2^(i-1)));
        q1 = halfPeriodIndex(candidatePixels);
        q2 = double(bitxor(uint8(q1), uint8(2^(nGray-i+1)-1)));
        fraction = phaseFraction(candidatePixels);
        center1 = (q1 + 0.5)/2 - fraction;
        center2 = (q2 + 0.5)/2 - fraction;
        k1 = round(center1);
        k2 = round(center2);
        stable = (0.5 - abs(center1-k1))*2*pi > recoveryPhaseGuard & ...
                 (0.5 - abs(center2-k2))*2*pi > recoveryPhaseGuard;
        accepted = candidatePixels(k1 == k2 & stable);
        recoveredMask(accepted) = true;
    end
end
grayResolvedMask = grayConfidenceMask | recoveredMask;

% 绝对相位
absolutePhase = wrappedPhase + 2*pi*k;

%% ==================== 7. 无效区域设为NaN ====================
validMask = strictValidMask | recoveredMask;
wrappedPhase(~wrappedValidMask) = NaN;
k(~validMask) = NaN;
absolutePhase(~validMask) = NaN;
halfPeriodIndex(~validMask) = NaN;
% 恢复点仅 k 唯一，半周期编号仍有两个候选，不输出假确定值。
halfPeriodIndex(recoveredMask) = NaN;
% 保留原始平均亮度和格雷码裕量，便于诊断被剔除的位置。

%% ==================== 8. 保存结果 ====================
result = struct();

% 主要结果
result.wrappedPhase = single(wrappedPhase);
result.k = single(k);
result.absolutePhase = single(absolutePhase);

% 辅助结果
result.halfPeriodIndex = single(halfPeriodIndex);
result.meanIntensity = single(meanIntensity);
result.grayMargin = single(grayMargin);
result.validMask = logical(validMask); % 绝对相位的有效掩膜，兼容旧接口
result.wrappedValidMask = wrappedValidMask;
result.strictValidMask = strictValidMask;
result.recoveredMask = recoveredMask;
result.modulation = single(modulation);
result.contrast = single(contrast);
result.masks = struct('modulation', modulationMask, ...
    'phaseUnsaturated', phaseSaturationMask, 'contrast', contrastMask, ...
    'referenceUnsaturated', referenceSaturationMask, ...
    'grayConfidence', grayConfidenceMask, 'grayUnsaturated', graySaturationMask, ...
    'grayResolved', grayResolvedMask);
result.grayFailureBits = grayFailureBits;

% 顺序剔除统计：互斥且总数等于全图像素数，不等于棋盘ROI有效率。
stageNames = {'相移调制幅值', '相移饱和', '黑白对比度', ...
    '参考图饱和', '格雷码未解决歧义', '格雷码饱和'};
stageMasks = {modulationMask, phaseSaturationMask, contrastMask, ...
    referenceSaturationMask, grayResolvedMask, graySaturationMask};
remaining = true(H, W);
rejectionReason = zeros(H, W, 'uint8');
rejectedCounts = zeros(1, numel(stageMasks));
for j = 1:numel(stageMasks)
    rejected = remaining & ~stageMasks{j};
    rejectionReason(rejected) = uint8(j);
    rejectedCounts(j) = nnz(rejected);
    remaining = remaining & stageMasks{j};
    fprintf('%s：新增剔除 %d，剩余 %d（全图）\n', ...
        stageNames{j}, rejectedCounts(j), nnz(remaining));
end
result.rejectionReason = rejectionReason;
result.stats = struct('stageNames', {stageNames}, ...
    'rejectedCounts', rejectedCounts, 'validCount', nnz(validMask), ...
    'totalCount', numel(validMask), 'strictValidCount', nnz(strictValidMask), ...
    'recoveredCount', nnz(recoveredMask));
assert(isequal(remaining, validMask), '诊断统计与最终掩膜不一致。');
fprintf('严格有效：%d；候选周期一致恢复：%d；最终有效：%d\n', ...
    nnz(strictValidMask), nnz(recoveredMask), nnz(validMask));

% 参数和说明
result.info = struct();

result.info.imageHeight = H;
result.info.imageWidth = W;
result.info.period = 40;
result.info.grayBits = nGray;

result.info.phaseShifts = ...
    [0, pi/2, pi, 3*pi/2];

result.info.initialPhase = 0;
result.info.minModulation = minModulation;
result.info.minContrast = minContrast;
result.info.grayConfidence = grayConfidence;
result.info.recoverGrayBoundary = recoverGrayBoundary;
result.info.recoveryPhaseGuard = recoveryPhaseGuard;
result.info.recoveryRule = ...
    'Exactly one unreliable Gray bit; both candidate k values agree away from rounding boundaries; all other masks pass.';
result.info.halfPeriodIndexInvalid = ...
    'NaN on invalid or recovered pixels: recovered k is unique but half-period index is ambiguous.';
result.info.removeSaturated = removeSaturated;
result.info.saturationValue = saturationValue;
result.info.grayFailureBits = 'bit 1..6 corresponds to GC1..GC6 confidence failure';
result.info.rejectionReason = '0 valid; 1..6 first failed stage in stats.stageNames';

result.info.phaseUnit = 'rad';
result.info.wrappedPhaseRange = '[0, 2*pi)';
result.info.phaseRelation = ...
    'absolutePhase = wrappedPhase + 2*pi*k';

result.info.grayThreshold = ...
    'grayBit = GC > GC_inv; pair threshold = (GC + GC_inv) / 2';
result.info.grayDecodeMethod = 'complementary_gray_code';
result.info.grayMarginDefinition = 'min over 6 pairs of abs(GC - GC_inv)/2';

result.info.grayCodeConfidence = ...
    'abs(GC - GC_inv)/2 > grayConfidence * (whiteImage - blackImage)';

result.info.invalidPixel = ...
    'wrappedPhase uses wrappedValidMask; absolutePhase/k use validMask; halfPeriodIndex uses strictValidMask. Diagnostics remain unmasked.';

result.info.kDescription = ...
    'k is calculated using six-bit Gray code and wrapped phase.';

result.info.inputDirectory = inputDir;

savePath = fullfile(outputDir, 'phase_results.mat');

% 使用v7，当前结果一般可以保存；
% 如果文件过大或MATLAB提示变量超过限制，可改为'-v7.3'
save(savePath, 'result', '-v7');

fprintf('单组相位解码完成。\n');
fprintf('图像尺寸：%d × %d\n', W, H);
fprintf('有效像素：%d / %d\n', ...
    nnz(validMask), numel(validMask));
fprintf('有效比例：%.2f%%\n', ...
    100 * nnz(validMask) / numel(validMask));
fprintf('结果已保存到：\n%s\n', savePath);

%% ==================== 9. 诊断显示 ====================
if showDiagnostics
    fig = figure('Name', '单组相位与掩膜诊断', 'Color', 'w');
    tiledlayout(2, 3, 'TileSpacing', 'compact');
    nexttile; imagesc(modulation); axis image; colorbar; title('四步调制幅值（未掩膜）');
    nexttile; imagesc(contrast); axis image; colorbar; title('黑白对比度（未掩膜）');
    nexttile; imagesc(grayMargin); axis image; colorbar; title('最小互补裕量（未掩膜）');
    ax = nexttile;
    imagesc(wrappedPhase, 'AlphaData', wrappedValidMask);
    set(ax, 'Color', [0.25 0.25 0.25]); axis image; colorbar; clim([0 2*pi]);
    title('包裹相位：仅相移掩膜');
    ax = nexttile;
    imagesc(absolutePhase, 'AlphaData', validMask);
    set(ax, 'Color', [0.25 0.25 0.25]); axis image; colorbar;
    title('绝对相位：完整掩膜');
    ax = nexttile;
    imagesc(rejectionReason); axis image; clim([-0.5 6.5]);
    colormap(ax, [0.85 0.85 0.85; 0.75 0.15 0.2; 1 0.4 0.4; ...
        0.15 0.35 0.75; 0.5 0.2 0.65; 1 0.65 0.1; 0.15 0.65 0.5]);
    cb = colorbar; cb.Ticks = 0:6; cb.TickLabels = [{'有效'}, stageNames];
    title('首次剔除原因（按统计顺序）');
    exportgraphics(fig, fullfile(outputDir, 'phase_diagnostics.png'), 'Resolution', 150);
    recoveryFig = figure('Name', '格雷码边界恢复', 'Color', 'w');
    recoveryStatus = uint8(strictValidMask);
    recoveryStatus(recoveredMask) = 2;
    imagesc(recoveryStatus); axis image; clim([-0.5 2.5]);
    colormap(gca, [0.2 0.2 0.2; 0.85 0.85 0.85; 0.1 0.75 0.4]);
    cb = colorbar; cb.Ticks = 0:2;
    cb.TickLabels = {'无效', '严格有效', '候选周期一致恢复'};
    title(sprintf('恢复 %d 像素；未插值', nnz(recoveredMask)));
    exportgraphics(recoveryFig, fullfile(outputDir, 'gray_recovery.png'), 'Resolution', 150);
end

%% ==================== 本地函数 ====================
function img = readGrayDouble(fileName)

    if ~isfile(fileName)
        error('找不到图像：%s', fileName);
    end

    img = imread(fileName);

    if ndims(img) == 3
        img = rgb2gray(img);
    end

    img = double(img);
end
