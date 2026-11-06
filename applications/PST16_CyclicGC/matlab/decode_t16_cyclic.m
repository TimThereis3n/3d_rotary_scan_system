function [phase,valid,whiteReference,candidateWrapped] = decode_t16_cyclic(folder,H,W,nGray,o)
% 四步相移和互补循环Gray解码，供标定和重建共用。
assert(ismember(nGray,[4,5]),'T16仅支持四位全周期或五位半周期编码。');
I1 = readFrame(folder,'PS1.bmp',H,W);
I2 = readFrame(folder,'PS2.bmp',H,W);
I3 = readFrame(folder,'PS3.bmp',H,W);
I4 = readFrame(folder,'PS4.bmp',H,W);
wrapped = mod(atan2(I4-I2,I1-I3),2*pi);
amplitude = 0.5*hypot(I4-I2,I1-I3);
closure = abs(I1+I3-I2-I4)./max(4*amplitude,1);
phaseUnsaturated = I1<o.saturationValue & I2<o.saturationValue & I3<o.saturationValue & I4<o.saturationValue;
valid = amplitude>=o.minModulation & amplitude>0 & phaseUnsaturated;
clear I1 I2 I3 I4;
black = readFrame(folder,'Black.bmp',H,W);
white = readFrame(folder,'White.bmp',H,W);
contrast = white-black;
valid = valid & contrast>=o.minContrast & black<o.saturationValue & white<o.saturationValue;
if o.opticalQuality
    valid = valid & 2*amplitude./max(contrast,1)>=o.minNormalizedModulation & closure<=o.maxFourStepClosure;
end
normalOpticalValid = valid;
if nargout>=4
    opticalValid = valid;
    if isfield(o,'recoveryMinModulation')
        opticalValid = amplitude>=o.recoveryMinModulation & amplitude>0 & ...
            contrast>=o.minContrast & black<o.saturationValue & white<o.saturationValue;
        % 相移饱和状态已在首轮检查，弱信号恢复仍使用相同饱和门限。
        opticalValid = opticalValid & phaseUnsaturated;
        if o.opticalQuality
            opticalValid = opticalValid & 2*amplitude./max(contrast,1)>=o.minNormalizedModulation & ...
                closure<=o.maxFourStepClosure;
        end
    end
end
index = zeros(H,W,'uint8'); bit = false(H,W);
word = zeros(H,W,'uint8'); weakMask = word; weakCount = word;
grayUnsaturated = true(H,W);
for i = 1:nGray
    a = readFrame(folder,sprintf('GC%d.bmp',i),H,W);
    b = readFrame(folder,sprintf('GC%d_inv.bmp',i),H,W);
    weak = 0.5*abs(a-b)<=o.grayConfidence.*max(contrast,0);
    valid = valid & ~weak;
    word = 2*word+uint8(a>b);
    weakMask = bitor(weakMask,uint8(weak).*uint8(2^(nGray-i)));
    weakCount = weakCount+uint8(weak);
    grayUnsaturated = grayUnsaturated & a<o.saturationValue & b<o.saturationValue;
    bit = xor(bit,a>b); index = 2*index+uint8(bit);
end
if nargout>=4
    % 光学质量合格时保留原始小数相位，供恢复条纹编号。
    candidateWrapped = single(wrapped);
    candidateWrapped(~(opticalValid & grayUnsaturated)) = NaN;
end
if nGray==4
    valid = valid & grayUnsaturated & min(wrapped,2*pi-wrapped)>o.phaseWrapGuard;
    phase = single(wrapped+2*pi*double(index));
else
    center = (double(index)+0.5)/2-wrapped/(2*pi);
    order = round(center);
    % 单位Gray不确定时，两个半周期解释必须给出同一个整周期号。
    alternative = bitxor(word,weakMask);
    otherIndex = zeros(H,W,'uint8'); prefix = zeros(H,W,'uint8');
    for shift = nGray:-1:1
        prefix = bitxor(prefix,uint8(bitget(alternative,shift)));
        otherIndex = 2*otherIndex+prefix;
    end
    otherCenter = (double(otherIndex)+0.5)/2-wrapped/(2*pi);
    stable = mod(order-round(otherCenter),16)==0 & ...
        0.5-abs(center-order)>0.05/(2*pi) & ...
        0.5-abs(otherCenter-round(otherCenter))>0.05/(2*pi);
    valid = normalOpticalValid & grayUnsaturated & (weakCount==0 | (weakCount==1 & stable));
    phase = single(mod(wrapped+2*pi*order,32*pi));
end
phase(~valid) = NaN;
if nargout>=3, whiteReference = uint8(white); end
end

function image = readFrame(folder,name,H,W)
path = fullfile(folder,name);
assert(isfile(path),'缺少采集图像：%s',path);
raw = imread(path);
if ndims(raw)==3, raw = rgb2gray(raw); end
assert(isa(raw,'uint8') && isequal(size(raw),[H,W]),'图像必须是与相机标定同尺寸的8位图：%s',path);
image = double(raw);
end
