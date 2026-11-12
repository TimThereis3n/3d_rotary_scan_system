function [filtered,changed] = trial_phase_filter(phase,depth,direct)
% 独立单视角试验：仅估计已有直接测量像素的相位，不填孔或修改默认流程。
% 无参数调用运行合成回归；正式试验固定3x3邻域及门限，不逐对象调参。
if nargin==0
    selfTest(); filtered=[]; changed=[]; return;
end
assert(isequal(size(phase),size(depth),size(direct)) && ismatrix(phase));
assert(islogical(direct) && all(isfinite(depth(direct))));
center=double(phase); measured=direct & isfinite(center) & isfinite(depth);
eligible=measured; eligible([1,end],:)=false; eligible(:,[1,end])=false;
sinSum=zeros(size(center)); cosSum=sinSum;
for dy=-1:1
    for dx=-1:1
        neighbor=circshift(center,[dy,dx]); z=circshift(depth,[dy,dx]);
        delta=atan2(sin(neighbor-center),cos(neighbor-center));
        valid=circshift(measured,[dy,dx]) & abs(double(z)-double(depth))<=0.5 & abs(delta)<=0.15;
        eligible=eligible & valid;
        delta(~valid)=0;
        weight=exp(-(dx^2+dy^2)/(2*0.8^2)-delta.^2/(2*0.08^2));
        sinSum=sinSum+weight.*sin(delta); cosSum=cosSum+weight.*cos(delta);
    end
end
correction=atan2(sinSum,cosSum);
eligible=eligible & abs(correction)<=0.03;
filtered=phase;
filtered(eligible)=single(mod(center(eligible)+correction(eligible),32*pi));
changed=eligible & filtered~=phase;
end

function selfTest()
phase=ones(21,23,'single'); depth=10*ones(size(phase),'single'); direct=true(size(phase));
[actual,changed]=trial_phase_filter(phase,depth,direct);
assert(isequal(actual,phase) && ~any(changed(:)),'常量相位被修改。');
[x,y]=meshgrid(1:23,1:21); phase=single(1+0.03*x+0.02*y);
actual=trial_phase_filter(phase,depth,direct);
assert(max(abs(double(actual(:))-double(phase(:))))<1e-6,'线性相位梯度被偏移。');
rng(12); phase=single(1+0.02*randn(size(phase)));
actual=trial_phase_filter(phase,depth,direct); roi=false(size(phase));roi(3:end-2,3:end-2)=true;
assert(std(double(actual(roi)))<0.8*std(double(phase(roi))),'合成噪声没有明显降低。');
phase=ones(21,23,'single')*single(2*pi-0.01);phase(11,12)=0.01;
actual=trial_phase_filter(phase,depth,direct);
assert(abs(atan2(sin(double(actual(11,12))),cos(double(actual(11,12)))))<0.02,'循环边界平均错误。');
phase(11,12)=NaN;direct(11,12)=false;before=phase;
actual=trial_phase_filter(phase,depth,direct);
assert(isequal(isfinite(actual),isfinite(before)) && isnan(actual(11,12)),'生成了无测量孔洞点。');
phase=ones(21,23,'single');phase(11,12)=1.02;direct(:)=true;depth(:,13:end)=12;
actual=trial_phase_filter(phase,depth,direct);
assert(actual(11,12)==phase(11,12),'跨越深度边界平滑。');
depth(:)=10;phase(:,13:end)=2;
actual=trial_phase_filter(phase,depth,direct);
assert(actual(11,12)==phase(11,12),'跨越相位边界平滑。');
fprintf('Phase-filter synthetic checks passed: constant, ramp, noise, wrap, missing data, depth/phase edges.\n');
end
