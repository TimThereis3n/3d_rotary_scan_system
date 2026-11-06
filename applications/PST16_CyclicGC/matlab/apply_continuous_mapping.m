function [depth,stats] = apply_continuous_mapping(phase,referenceDepth,modelFile,calibrationFile,wrapGuard)
% 用连续相位映射重算已有测量点，参考深度只用于选择循环分支。
s = load(modelFile,'model'); model = s.model;
assert(strcmp(model.format,'pst16_continuous_forward_v1'),'连续映射文件格式不匹配。');
assert(isequal(size(phase),size(referenceDepth)) && ...
    isequal(double(model.imageSize(:)'),double(size(phase))),'连续映射尺寸不匹配。');
source = strrep(char(model.sourceCalibration),'\','/');
target = strrep(char(calibrationFile),'\','/');
assert((ispc && strcmpi(source,target)) || strcmp(source,target), ...
    '连续映射与当前标定文件不匹配，请重新拟合。');
assert(abs(model.cycleRangeRad-32*pi)<1e-8 && all(isfinite(model.coeff)), ...
    '连续映射参数无效。');
depth = nan(size(referenceDepth),'single');
if nargin<5, wrapGuard = 0.25; end
cal = load(calibrationFile,'R_all','t_all','cameraParams','info');
K = double(cal.cameraParams.IntrinsicMatrix');
fraction = mod(phase,2*pi);
eligible = isfinite(referenceDepth) | min(fraction,2*pi-fraction)>wrapGuard | wrapGuard==0;
ids = find(eligible & isfinite(phase));
for first = 1:60000:numel(ids)
    block = ids(first:min(first+59999,numel(ids)));
    [row,col] = ind2sub(size(phase),block);
    x = (col-1-model.pixelCenter(1))/model.pixelScale(1);
    y = (row-1-model.pixelCenter(2))/model.pixelScale(2);
    parts = zeros(numel(block),3);
    for j = 1:numel(model.coeff)
        term = double(model.terms(j,:));
        parts(:,term(3)+1) = parts(:,term(3)+1)+ ...
            model.coeff(j).*x.^term(1).*y.^term(2);
    end
    reference = double(referenceDepth(block));
    extra = ~isfinite(reference);
    lo = nan(size(reference)); hi = lo;
    if any(extra)
        pixels = undistort_t16_pixels([col(extra),row(extra)],cal.cameraParams);
        ray = K\[pixels';ones(1,size(pixels,1))];
        planes = zeros(nnz(extra),size(cal.R_all,3));
        for g = 1:size(cal.R_all,3)
            normal = cal.R_all(3,:,g)';
            planes(:,g) = (cal.t_all(g,:)*normal)./(normal'*ray)';
        end
        lo(extra) = min(planes,[],2); hi(extra) = max(planes,[],2);
        reference(extra) = (lo(extra)+hi(extra))/2;
    end
    q = (1./reference-1/model.referenceDepthMM)/model.inverseDepthScale;
    predicted = parts(:,1)+parts(:,2).*q+parts(:,3).*q.^2;
    p = double(phase(block));
    lifted = p+model.cycleRangeRad*round((predicted-p)/model.cycleRangeRad);
    support = true(size(q));
    if any(extra)
        qlo = (1./lo(extra)-1/model.referenceDepthMM)/model.inverseDepthScale;
        qhi = (1./hi(extra)-1/model.referenceDepthMM)/model.inverseDepthScale;
        plo = parts(extra,1)+parts(extra,2).*qlo+parts(extra,3).*qlo.^2;
        phi = parts(extra,1)+parts(extra,2).*qhi+parts(extra,3).*qhi.^2;
        lower = ceil((min(plo,phi)-p(extra))/model.cycleRangeRad);
        upper = floor((max(plo,phi)-p(extra))/model.cycleRangeRad);
        roi = double(cal.info.boardCoverageROI);
        inside = col(extra)>=roi(1) & col(extra)<=roi(3) & ...
            row(extra)>=roi(2) & row(extra)<=roi(4);
        monotonic = (parts(extra,2)+2*parts(extra,3).*qlo).* ...
            (parts(extra,2)+2*parts(extra,3).*qhi)>0;
        support(extra) = lower==upper & inside & monotonic;
        lifted(extra) = p(extra)+model.cycleRangeRad*lower;
    end
    stable = true(size(q));
    for iteration = 1:6
        derivative = parts(:,2)+2*parts(:,3).*q;
        stable = stable & isfinite(derivative) & abs(derivative)>1e-8;
        step = (parts(:,1)+parts(:,2).*q+parts(:,3).*q.^2-lifted)./derivative;
        q = q-step;
    end
    z = 1./(1/model.referenceDepthMM+model.inverseDepthScale*q);
    residual = abs(parts(:,1)+parts(:,2).*q+parts(:,3).*q.^2-lifted);
    % 沿用原有有效区域，并限制在拟合数据的总深度范围内。
    support(extra) = support(extra) & z(extra)>=lo(extra) & z(extra)<=hi(extra);
    keep = support & stable & isfinite(z) & z>=model.depthBoundsMM(1) & ...
        z<=model.depthBoundsMM(2) & residual<1e-6;
    depth(block(keep)) = single(z(keep));
end
valid = isfinite(depth);
existing = valid & isfinite(referenceDepth);
delta = abs(double(depth(existing))-double(referenceDepth(existing)));
stats = struct('pointCount',nnz(valid),'medianChangeMM',median(delta), ...
    'p95ChangeMM',prctile(delta,95),'heldOutRMSEMM',model.heldOutRMSEMM, ...
    'additionalMeasuredCount',nnz(valid & ~isfinite(referenceDepth)));
end
