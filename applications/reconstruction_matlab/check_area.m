phaseFile = '.\onegroup_depth_result\phase_results.mat';
depthFile = '.\depth_results\depth_calibration.mat';

% 读取实物绝对相位
S = load(phaseFile, 'result');
absolutePhase = S.result.absolutePhase;
phaseValid = S.result.validMask & isfinite(absolutePhase);

% 读取深度映射有效区域
D = matfile(depthFile);
depthValid = D.valid_mask;

assert(isequal(size(phaseValid), size(depthValid)), ...
    '绝对相位图和深度映射掩膜尺寸不一致。');

% 重叠区域
overlapMask = phaseValid & depthValid;
uncoveredMask = phaseValid & ~depthValid;

% 显示绝对相位与覆盖边界
figure('Name', '深度映射覆盖检查', 'Color', 'w');

imagesc(absolutePhase, 'AlphaData', phaseValid);
axis image;
colormap turbo;
colorbar;
hold on;

% 绿色：深度映射有效边界
contour(depthValid, [0.5 0.5], ...
    'Color', [0 1 0], 'LineWidth', 2);

% 红色：有绝对相位但没有深度映射的区域
contour(uncoveredMask, [0.5 0.5], ...
    'Color', [1 0 0], 'LineWidth', 1.5);

title({
    '绝对相位与深度映射覆盖区域'
    '绿色：可重建区域；红色：未覆盖区域'
});