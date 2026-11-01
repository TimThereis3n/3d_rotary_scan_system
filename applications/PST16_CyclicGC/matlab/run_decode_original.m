clear;
clc;

% 当前输入是生成的投影原图，不是相机照片。
scriptDir = fileparts(mfilename('fullpath'));
inputDir = fullfile(scriptDir, '..', 'Patterns_PST16_CyclicGC4');
outputDir = fullfile(scriptDir, 'results', ['original_', char(datetime('now', 'Format', 'yyyyMMdd_HHmmss_SSS'))]);
addpath(scriptDir);
result = dephase_t16_cyclic(inputDir, outputDir, ...
    'removeSaturated', false, 'showDiagnostics', true);

% 只有投影原图才知道每列的真实投影坐标；不得用于真实相机图消歧。
x = 0:result.info.imageWidth-1;
expectedOrder = mod(floor(x/16), 16);
expectedPhase = mod(2*pi*x/16, 32*pi);
orderError = double(result.cycleIndexRaw) - expectedOrder;
phaseError = mod(double(result.cyclicPhase) - expectedPhase + 16*pi, 32*pi) - 16*pi;
validError = abs(phaseError(result.validMask));
assert(all(orderError(:) == 0), '原图Gray周期号解码不正确。');
assert(~isempty(validError) && max(validError) < 0.005, '非边界像素的循环相位误差超出8位量化预期。');
verification = struct('grayIndexMismatchPixels', nnz(orderError), ...
    'maxValidCyclicPhaseErrorRad', max(validError), ...
    'validPixels', nnz(result.validMask), 'boundaryRiskPixels', nnz(result.boundaryRiskMask), ...
    'note', 'Generated projector images only. Not a camera/depth accuracy validation.');
save(fullfile(outputDir, 'original_verification.mat'), 'verification');
fprintf('原图核对通过：周期号错误 %d；有效循环相位最大误差 %.8f rad。\n', ...
    verification.grayIndexMismatchPixels, verification.maxValidCyclicPhaseErrorRad);
fprintf('输出目录：%s\n', outputDir);

profileFig = figure('Name', 'Original T16 cyclic phase profile', 'Color', 'w', 'Position', [100 100 1200 650]);
tiledlayout(profileFig, 2, 1, 'Padding', 'compact');
nexttile; plot(x, expectedPhase, 'k-', x, double(result.cyclicPhase(1,:)), 'r.');
xlabel('Projector x (0-based)'); ylabel('Cyclic phase (rad)');
legend('Expected modulo 16 periods', 'Decoded valid samples'); grid on;
nexttile; plot(x, phaseError(1,:), '.');
xlabel('Projector x (0-based)'); ylabel('Phase error (rad)'); grid on;
exportgraphics(profileFig, fullfile(outputDir, 'original_phase_profile.png'), 'Resolution', 120);
