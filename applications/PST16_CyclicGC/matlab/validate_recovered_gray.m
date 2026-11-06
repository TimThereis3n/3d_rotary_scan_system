function [mask,rejected] = validate_recovered_gray(phase,mask,inputDir,strongThreshold,wrapped,grayBits)
% 低置信度 Gray 可由邻域辅助；强 Gray 与恢复周期号冲突时拒绝。
ids = find(mask);
if nargin<6, grayBits = 4; end
rejected = false(size(mask));
if isempty(ids), return; end
white = imread(fullfile(inputDir,'White.bmp'));
black = imread(fullfile(inputDir,'Black.bmp'));
if ndims(white)==3, white = rgb2gray(white); black = rgb2gray(black); end
contrast = max(double(white(ids))-double(black(ids)),1);
if nargin<5
    values = zeros(numel(ids),4);
    for i = 1:4
        frame = imread(fullfile(inputDir,sprintf('PS%d.bmp',i)));
        if ndims(frame)==3, frame = rgb2gray(frame); end
        values(:,i) = double(frame(ids));
    end
    fraction = mod(atan2(values(:,4)-values(:,2),values(:,1)-values(:,3)),2*pi);
else
    fraction = double(wrapped(ids));
end
% 用实测小数相位求整数周期号，避免single在2*pi整数倍附近向下取整错位。
order = uint8(mod(round((double(phase(ids))-fraction)/(2*pi)),16));
if grayBits==4
    candidates = order;
else
    assert(grayBits==5,'不支持的Gray位数。');
    half = floor(mod(double(phase(ids)),32*pi)/pi);
    candidates = uint8(mod(half+[-1,0,1],32));
end
gray = bitxor(candidates,bitshift(candidates,-1));
conflict = false(size(gray));
for i = 1:grayBits
    a = imread(fullfile(inputDir,sprintf('GC%d.bmp',i)));
    b = imread(fullfile(inputDir,sprintf('GC%d_inv.bmp',i)));
    if ndims(a)==3, a = rgb2gray(a); b = rgb2gray(b); end
    difference = (double(a(ids))-double(b(ids)))./contrast;
    expected = logical(bitget(gray,grayBits+1-i));
    conflict = conflict | ((difference>0)~=expected & abs(difference)>strongThreshold);
end
if grayBits==5
    center = (double(candidates)+0.5)*pi;
    distance = abs(mod(double(phase(ids))-center+16*pi,32*pi)-16*pi);
    conflict = conflict | distance>pi/2+0.05;
end
rejected(ids(all(conflict,2))) = true;
mask(rejected) = false;
end
