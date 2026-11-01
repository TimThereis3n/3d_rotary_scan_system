function result = dephase_t16_cyclic(inputDir, outputDir, varargin)
%DEPHASE_T16_CYCLIC 解码一组14张T16四位循环互补Gray码图像。
% result = dephase_t16_cyclic(inputDir, outputDir, 'removeSaturated', false)
% 原始投影图含合法255，验证原图时关闭饱和剔除；相机图默认开启。
% k=floor(x/16)，r=mod(k,16)，g=bitxor(r,bitshift(r,-1))。
% GC1为最高位，GC4为最低位；相移顺序为0、pi/2、pi、3*pi/2。
% cyclicPhase = wrappedPhase + 2*pi*r，只在[0,32*pi)内循环。
% 没有独立标定约束时，不生成完整绝对相位，也不计算深度。
% outputDir为空时只返回结果；非空时必须是新目录，不覆盖已有结果。

parser = inputParser;
parser.addParameter('minModulation', 8, @(v) isscalar(v) && isfinite(v) && v >= 0);
parser.addParameter('minContrast', 20, @(v) isscalar(v) && isfinite(v) && v > 0);
parser.addParameter('grayConfidence', 0.05, @(v) isscalar(v) && isfinite(v) && v >= 0 && v < 0.5);
parser.addParameter('removeSaturated', true, @(v) islogical(v) && isscalar(v));
parser.addParameter('saturationValue', 245, @(v) isscalar(v) && isfinite(v) && v > 0 && v <= 255);
parser.addParameter('opticalQuality', true, @(v) islogical(v) && isscalar(v));
parser.addParameter('phaseWrapGuard', 0.02, @(v) isscalar(v) && isfinite(v) && v >= 0 && v < pi);
parser.addParameter('showDiagnostics', true, @(v) islogical(v) && isscalar(v));
parser.parse(varargin{:});
options = parser.Results;
inputDir = char(inputDir);
outputDir = char(outputDir);
if ~isfolder(inputDir)
    error('PST16:MissingInput', '找不到输入图像目录：%s', inputDir);
end
if ~isempty(outputDir) && (isfolder(outputDir) || isfile(outputDir))
    error('PST16:ExistingOutput', '输出路径已存在，拒绝覆盖：%s', outputDir);
end

names = [{'Black.bmp', 'White.bmp'}, ...
    arrayfun(@(i) sprintf('GC%d.bmp', i), 1:4, 'UniformOutput', false), ...
    arrayfun(@(i) sprintf('GC%d_inv.bmp', i), 1:4, 'UniformOutput', false), ...
    arrayfun(@(i) sprintf('PS%d.bmp', i), 1:4, 'UniformOutput', false)];
for i = 1:numel(names)
    if ~isfile(fullfile(inputDir, names{i}))
        error('PST16:MissingImage', '缺少规定图像：%s', fullfile(inputDir, names{i}));
    end
end

%% 四步相移：仅由相移图计算包裹相位和条纹质量。
I1 = readGrayDouble(fullfile(inputDir, 'PS1.bmp'), []);
[H, W] = size(I1);
I2 = readGrayDouble(fullfile(inputDir, 'PS2.bmp'), [H, W]);
I3 = readGrayDouble(fullfile(inputDir, 'PS3.bmp'), [H, W]);
I4 = readGrayDouble(fullfile(inputDir, 'PS4.bmp'), [H, W]);
numerator = I4 - I2;
denominator = I1 - I3;
wrappedPhaseRaw = mod(atan2(numerator, denominator), 2*pi);
modulation = 0.5 * hypot(numerator, denominator);
meanIntensity = (I1 + I2 + I3 + I4) / 4;
fourStepClosure = abs(I1 + I3 - I2 - I4) ./ max(4 * modulation, 1);
phaseSaturationMask = true(H, W);
if options.removeSaturated
    phaseSaturationMask = I1 < options.saturationValue & I2 < options.saturationValue & ...
        I3 < options.saturationValue & I4 < options.saturationValue;
end
wrappedValidMask = modulation >= options.minModulation & modulation > 0 & phaseSaturationMask;
clear I1 I2 I3 I4 numerator denominator;

%% 黑白参考和四位互补Gray码；不是旧版半周期编码。
blackImage = readGrayDouble(fullfile(inputDir, 'Black.bmp'), [H, W]);
whiteImage = readGrayDouble(fullfile(inputDir, 'White.bmp'), [H, W]);
contrast = whiteImage - blackImage;
contrastMask = contrast >= options.minContrast;
referenceSaturationMask = true(H, W);
if options.removeSaturated
    referenceSaturationMask = blackImage < options.saturationValue & whiteImage < options.saturationValue;
end
normalizedModulation = 2 * modulation ./ max(contrast, 1);
binaryBit = false(H, W);
cycleIndexRaw = zeros(H, W, 'uint8');
grayMargin = inf(H, W);
grayFailureBits = zeros(H, W, 'uint8');
graySaturationMask = true(H, W);
for i = 1:4
    grayImage = readGrayDouble(fullfile(inputDir, sprintf('GC%d.bmp', i)), [H, W]);
    inverseImage = readGrayDouble(fullfile(inputDir, sprintf('GC%d_inv.bmp', i)), [H, W]);
    difference = grayImage - inverseImage;
    margin = 0.5 * abs(difference);
    grayMargin = min(grayMargin, margin);
    failed = margin <= options.grayConfidence .* max(contrast, 0);
    grayFailureBits = bitor(grayFailureBits, uint8(failed) .* uint8(2^(i-1)));
    binaryBit = xor(binaryBit, difference > 0);
    cycleIndexRaw = 2 * cycleIndexRaw + uint8(binaryBit);
    if options.removeSaturated
        graySaturationMask = graySaturationMask & grayImage < options.saturationValue & ...
            inverseImage < options.saturationValue;
    end
end
grayConfidenceMask = grayFailureBits == 0;
opticalQualityMask = true(H, W);
if options.opticalQuality
    opticalQualityMask = normalizedModulation >= 0.20 & fourStepClosure <= 0.20;
end

%% 周期边界保护。
% 整周期Gray跳变与atan2跨周重合。即使理想BMP，8位量化也可能把边界
% 0相位推到2*pi一侧，造成一周错误；先保守标记，不套用旧半周期恢复。
phaseWrapDistance = min(wrappedPhaseRaw, 2*pi - wrappedPhaseRaw);
boundaryRiskMask = phaseWrapDistance <= options.phaseWrapGuard;
validMask = wrappedValidMask & contrastMask & referenceSaturationMask & ...
    graySaturationMask & grayConfidenceMask & opticalQualityMask & ~boundaryRiskMask;
cyclicPhaseRaw = wrappedPhaseRaw + 2*pi * double(cycleIndexRaw);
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
result.info = struct('imageWidth', W, 'imageHeight', H, 'frameCount', 14, ...
    'period', 16, 'grayBits', 4, 'cycleCount', 16, 'phaseUnit', 'rad', ...
    'wrappedPhaseRange', '[0,2*pi)', 'cyclicPhaseRange', '[0,32*pi)', ...
    'isAbsolutePhase', false, 'inputDirectory', inputDir, 'options', options);
result.info.phaseRelation = 'cyclicPhase=wrappedPhase+2*pi*r; true absolute phase additionally needs 32*pi*m';
result.info.invalidPixel = 'NaN in masked phase/index arrays; raw arrays are diagnostic only';
result.info.boundaryHandling = 'Reject near phase wraps; no spatial filling or half-period Gray recovery';
result.stats = struct('totalPixels', H*W, 'wrappedValidPixels', nnz(wrappedValidMask), ...
    'grayConfidentPixels', nnz(grayConfidenceMask), 'boundaryRiskPixels', nnz(boundaryRiskMask), ...
    'validPixels', nnz(validMask), 'validRatio', nnz(validMask)/(H*W));

%% 只写入新输出目录，保留输入与已有实验结果。
if ~isempty(outputDir)
    mkdir(outputDir);
    save(fullfile(outputDir, 'phase_results.mat'), 'result', '-v7.3');
    imwrite(uint8(validMask)*255, fullfile(outputDir, 'valid_mask.png'));
    imwrite(uint8(boundaryRiskMask)*255, fullfile(outputDir, 'boundary_risk_mask.png'));
    imwrite(encodePhase(wrappedPhase, wrappedValidMask, 10000), fullfile(outputDir, 'wrapped_phase_raw16.png'));
    imwrite(encodePhase(cyclicPhase, validMask, 100), fullfile(outputDir, 'cyclic_phase_raw16.png'));
    summary = struct('info', result.info, 'stats', result.stats, ...
        'pngEncoding', '0 invalid; otherwise (raw16-1)/scale; wrapped scale=10000, cyclic scale=100');
    writeText(fullfile(outputDir, 'summary.json'), jsonencode(summary, 'PrettyPrint', true));
end

if options.showDiagnostics
    fig = figure('Name', 'T16 cyclic phase (NOT absolute)', 'Color', 'w', 'Position', [100 100 1300 720]);
    tiledlayout(fig, 2, 3, 'Padding', 'compact');
    nexttile; imagesc(whiteImage); axis image; colorbar; title('White reference');
    nexttile; imagesc(wrappedPhase); axis image; colorbar; clim([0, 2*pi]); title('Wrapped phase (rad)');
    nexttile; imagesc(cycleIndex); axis image; colorbar; clim([0, 15]); title('Gray order modulo 16');
    nexttile; imagesc(cyclicPhase); axis image; colorbar; clim([0, 32*pi]); title('Cyclic phase: modulo 16 periods');
    nexttile; imagesc(validMask); axis image; colorbar; title('Valid cyclic phase mask');
    nexttile; imagesc(boundaryRiskMask); axis image; colorbar; title('Phase-wrap boundary risk');
    if ~isempty(outputDir)
        exportgraphics(fig, fullfile(outputDir, 'phase_diagnostics.png'), 'Resolution', 120);
    end
end
fprintf('T16循环相位：%d x %d；有效 %d / %d（%.2f%%）；边界风险 %d 像素。\n', ...
    W, H, nnz(validMask), H*W, 100*nnz(validMask)/(H*W), nnz(boundaryRiskMask));
fprintf('结果是模16周循环相位，不是完整绝对相位。\n');
end

function image = readGrayDouble(path, expectedSize)
image = imread(path);
if ~isa(image, 'uint8')
    error('PST16:ImageType', '输入必须是8位BMP：%s', path);
end
if ndims(image) == 3
    image = rgb2gray(image);
end
if ~ismatrix(image) || (~isempty(expectedSize) && ~isequal(size(image), expectedSize))
    error('PST16:ImageSize', '输入图像尺寸不一致：%s', path);
end
image = double(image);
end

function encoded = encodePhase(phase, mask, scale)
encoded = zeros(size(phase), 'uint16');
encoded(mask) = uint16(round(phase(mask)*scale) + 1);
end

function writeText(path, text)
file = fopen(path, 'w', 'n', 'UTF-8');
if file < 0
    error('PST16:WriteFailed', '不能写入：%s', path);
end
cleanup = onCleanup(@() fclose(file));
fprintf(file, '%s\n', text);
end
