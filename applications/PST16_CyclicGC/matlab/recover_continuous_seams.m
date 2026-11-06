function [depth,recoveryMask,recoveredPhase,details] = recover_continuous_seams(depth,wrapped,white,modelFile,calibrationFile,maxGap,direction)
% 两侧独立外推只确定周期号，深度仍取自目标像素的实测相位。
if nargin<7, direction = 1; end % 0双向独立验证，1左右，2上下
if direction==0
    [horizontal,mh,ph] = recover_continuous_seams(depth,wrapped,white,modelFile,calibrationFile,maxGap,1);
    [vertical,mv,pv] = recover_continuous_seams(depth,wrapped,white,modelFile,calibrationFile,maxGap,2);
    conflict = mh & mv & abs(horizontal-vertical)>0.1;
    recoveryMask = (mh | mv) & ~conflict;
    recoveredPhase = ph;
    depth(mh & ~conflict) = horizontal(mh & ~conflict);
    depth(mv & ~mh & ~conflict) = vertical(mv & ~mh & ~conflict);
    recoveredPhase(mv & ~mh) = pv(mv & ~mh);
    recoveredPhase(~recoveryMask) = NaN;
    details = struct('horizontalCount',nnz(mh),'verticalCount',nnz(mv),'conflictCount',nnz(conflict));
    return;
end
assert(ismember(direction,[1,2]),'恢复方向必须是0、1或2。');
if direction==2
    depth = depth'; wrapped = wrapped'; white = white';
end
s = load(modelFile,'model'); model = s.model;
prior = nan(size(depth),'single');
phase = nan(size(depth),'single');
for row = 1:size(depth,1)
    cols = find(isfinite(depth(row,:)));
    candidates = find(diff(cols)>=2 & diff(cols)<=maxGap+1);
    for j = candidates
        lo = cols(j); hi = cols(j+1); target = lo+1:hi-1;
        if abs(depth(row,lo)-depth(row,hi))>0.8, continue; end
        left = cols(max(1,j-7):j); left = left(left>=lo-10);
        right = cols(j+1:min(j+8,numel(cols))); right = right(right<=hi+10);
        if min(numel(left),numel(right))<4, continue; end
        cl = polyfit(left-lo,double(depth(row,left)),1);
        cr = polyfit(right-hi,double(depth(row,right)),1);
        if max(std(polyval(cl,left-lo)-double(depth(row,left)),1), ...
                std(polyval(cr,right-hi)-double(depth(row,right)),1))>0.12, continue; end
        pl = polyval(cl,target-lo); pr = polyval(cr,target-hi);
        if max(abs(pl-pr))>0.35, continue; end
        edge = double(white(row,[lo,hi])); g = double(white(row,target));
        if abs(diff(edge))>24, continue; end
        ok = isfinite(wrapped(row,target)) & g>=max(20,min(edge)-18) & g<=max(edge)+18;
        target = target(ok);
        if isempty(target), continue; end
        z = (pl(ok)+pr(ok))/2;
        x = (target-1-model.pixelCenter(1))/model.pixelScale(1);
        y = (row-1-model.pixelCenter(2))/model.pixelScale(2);
        if direction==2
            x = (row-1-model.pixelCenter(1))/model.pixelScale(1);
            y = (target-1-model.pixelCenter(2))/model.pixelScale(2);
        end
        q = (1./z-1/model.referenceDepthMM)/model.inverseDepthScale;
        expected = zeros(size(z));
        for k = 1:numel(model.coeff)
            term = double(model.terms(k,:));
            expected = expected+model.coeff(k)*x.^term(1).*y.^term(2).*q.^term(3);
        end
        w = double(wrapped(row,target));
        measured = w+2*pi*round((expected-w)/(2*pi));
        keep = abs(measured-expected)<=0.35;
        prior(row,target(keep)) = single(z(keep));
        phase(row,target(keep)) = single(mod(measured(keep),model.cycleRangeRad));
    end
end
if direction==2
    phase = phase'; prior = prior'; depth = depth';
end
[candidate,~] = apply_continuous_mapping(phase,prior,modelFile,calibrationFile);
recoveryMask = ~isfinite(depth) & abs(candidate-prior)<=0.4;
depth(recoveryMask) = candidate(recoveryMask);
recoveredPhase = phase; recoveredPhase(~recoveryMask) = NaN;
details = struct('direction',direction,'pointCount',nnz(recoveryMask));
end
