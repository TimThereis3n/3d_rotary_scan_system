function test_dephase_t16_cyclic()
% 验证周期混叠边界、质量掩膜和输入/输出保护，而非深度或硬件精度。
scriptDir = fileparts(mfilename('fullpath'));
addpath(scriptDir);
temporaryRoot = fullfile(scriptDir, 'results', 'test-temp');
if ~isfolder(temporaryRoot), mkdir(temporaryRoot); end
fixture = tempname(temporaryRoot);
mkdir(fixture);
cleanup = onCleanup(@() rmdir(fixture, 's'));
x = 0:1279;
phase = 2*pi*x/16;
r = uint8(mod(floor(x/16),16));
g = bitxor(r, bitshift(r,-1));
for i = 1:4
    row = uint8(round(127.5+127.5*cos(phase+(i-1)*pi/2)));
    imwrite(repmat(row,2,1), fullfile(fixture,sprintf('PS%d.bmp',i)));
    row = uint8(bitget(g,5-i))*255;
    imwrite(repmat(row,2,1), fullfile(fixture,sprintf('GC%d.bmp',i)));
    imwrite(repmat(255-row,2,1), fullfile(fixture,sprintf('GC%d_inv.bmp',i)));
end
imwrite(zeros(2,1280,'uint8'),fullfile(fixture,'Black.bmp'));
imwrite(255*ones(2,1280,'uint8'),fullfile(fixture,'White.bmp'));
result = dephase_t16_cyclic(fixture,'','removeSaturated',false,'showDiagnostics',false);
assert(isequal(result.cycleIndexRaw,repmat(r,2,1)));
assert(all(result.boundaryRiskMask(:,1:16:end),'all'));
assert(~any(result.validMask(:,1:16:end),'all'));
assert(nnz(result.validMask)==2400);
expected = mod(phase,32*pi);
error = mod(double(result.cyclicPhase)-expected+16*pi,32*pi)-16*pi;
assert(max(abs(error(result.validMask)))<0.005);
assert(~result.info.isAbsolutePhase && ~isfield(result,'absolutePhase'));

% 注入低调制、低Gray裕量及饱和，检查独立拒绝证据。
% 先模拟不饱和相机响应，避免原图White=255让全部像素提前无效。
files = dir(fullfile(fixture,'*.bmp'));
for i = 1:numel(files)
    path = fullfile(fixture,files(i).name);
    image = imread(path);
    imwrite(uint8(round(10+0.6*double(image))),path);
end
for i = 1:4
    path = fullfile(fixture,sprintf('PS%d.bmp',i));
    image = imread(path); image(:,3)=100; imwrite(image,path);
end
for suffix = {'','_inv'}
    path = fullfile(fixture,['GC4',suffix{1},'.bmp']);
    image = imread(path); image(:,4)=100; imwrite(image,path);
end
path = fullfile(fixture,'PS1.bmp');
image = imread(path); image(:,5)=255; imwrite(image,path);
result = dephase_t16_cyclic(fixture,'','showDiagnostics',false);
assert(~any(result.wrappedValidMask(:,3)));
assert(all(bitand(result.grayFailureBits(:,4),uint8(8))~=0));
assert(~any(result.wrappedValidMask(:,5)));
assert(all(isnan(result.cyclicPhase(:,3:5)),'all'));
assert(all(result.validMask(:,6)), '质量拒绝不能误删正常控制像素。');

% 已有输出目录和不完整输入必须被拒绝，不能覆盖或静默解码。
output = fullfile(fixture,'existing'); mkdir(output);
expectError(@() dephase_t16_cyclic(fixture,output,'showDiagnostics',false),'PST16:ExistingOutput');
delete(fullfile(fixture,'GC4_inv.bmp'));
expectError(@() dephase_t16_cyclic(fixture,'','showDiagnostics',false),'PST16:MissingImage');
fprintf('T16循环相位回归通过：5段循环、跨周量化、质量拒绝和输出保护。\n');
end

function expectError(action,identifier)
try
    action();
catch exception
    assert(strcmp(exception.identifier,identifier),exception.message);
    return;
end
error('预期错误未发生：%s',identifier);
end
