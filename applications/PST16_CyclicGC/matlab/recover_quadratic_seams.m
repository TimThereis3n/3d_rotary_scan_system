function [depth,mask,phase,details] = recover_quadratic_seams(depth,anchors,wrapped,modelFile,calFile,inputDir,radii,grayThreshold,grayBits)
% 独立拟合缺口两侧的二维曲面，只恢复有实测相位的内部缺点。
s = load(modelFile,'model'); model = s.model;
if nargin<9, grayBits = 4; end
interior = imfill(isfinite(depth),'holes') & ~isfinite(depth) & isfinite(wrapped);
[rows,cols] = find(interior);
phase = nan(size(depth),'single'); mask = false(size(depth));
blocked = false(size(depth)); counts = zeros(size(radii));
for r = 1:numel(radii)
    priorValues = quadraticPrior(anchors,rows,cols,radii(r));
    good = isfinite(priorValues);
    row = rows(good); col = cols(good); z = priorValues(good);
    x = (col-1-model.pixelCenter(1))/model.pixelScale(1);
    y = (row-1-model.pixelCenter(2))/model.pixelScale(2);
    q = (1./z-1/model.referenceDepthMM)/model.inverseDepthScale;
    expected = zeros(size(z));
    for j = 1:numel(model.coeff)
        term = double(model.terms(j,:));
        expected = expected+model.coeff(j).*x.^term(1).*y.^term(2).*q.^term(3);
    end
    ids = sub2ind(size(depth),row,col);
    w = double(wrapped(ids)); measured = w+2*pi*round((expected-w)/(2*pi));
    keep = abs(measured-expected)<=0.35;
    prior = nan(size(depth),'single'); candidatePhase = prior;
    prior(ids(keep)) = single(z(keep));
    candidatePhase(ids(keep)) = single(mod(measured(keep),model.cycleRangeRad));
    [candidate,~] = apply_continuous_mapping(candidatePhase,prior,modelFile,calFile);
    accepted = abs(candidate-prior)<=0.4;
    conflict = mask & accepted & abs(depth-candidate)>0.1;
    blocked = blocked | conflict;
    % 各尺度始终使用原始锚点；恢复点不参与下一尺度拟合。
    counts(r) = nnz(accepted & ~blocked);
    append = accepted & ~blocked & ~mask;
    depth(append) = candidate(append); phase(append) = candidatePhase(append);
    mask = (mask | append) & ~blocked;
    depth(blocked) = NaN; phase(blocked) = NaN;
end
[mask,rejected] = validate_recovered_gray(phase,mask,inputDir,grayThreshold,wrapped,grayBits);
depth(rejected) = NaN; phase(rejected) = NaN;
details = struct('radiusCounts',counts,'conflictCount',nnz(blocked),'grayRejectedCount',nnz(rejected));
end

function prior = quadraticPrior(depth,rows,cols,radius)
[dy,dx] = ndgrid(-radius:radius,-radius:radius);
dx = dx(:); dy = dy(:); u = dx/radius; v = dy/radius;
B = [ones(size(u)),u,v,u.^2,u.*v,v.^2];
gaussian = exp(-(dx.^2+dy.^2)/(2*(radius*0.6)^2));
sides = [dx<0,dx>0,dy<0,dy>0];
prior = nan(size(rows));
for i = 1:numel(rows)
    yy = rows(i)+dy; xx = cols(i)+dx;
    inside = yy>=1 & yy<=size(depth,1) & xx>=1 & xx<=size(depth,2);
    z = zeros(size(u));
    z(inside) = double(depth(sub2ind(size(depth),yy(inside),xx(inside))));
    finite = inside & isfinite(z); z(~finite) = 0;
    estimates = nan(1,4);
    for side = 1:4
        if nnz(finite & sides(:,side))<25, continue; end
        weights = double(finite & sides(:,side)).*gaussian;
        A = B'*(weights.*B); eigenvalues = eig(A);
        if min(eigenvalues)<=1e-5 || max(eigenvalues)>=1e5*min(eigenvalues), continue; end
        coefficient = A\(B'*(weights.*z));
        rms = sqrt(sum(weights.*(B*coefficient-z).^2)/sum(weights));
        if rms<=0.12, estimates(side) = coefficient(1); end
    end
    pair = [NaN,NaN];
    for side = 1:2
        values = estimates(2*side-1:2*side);
        if all(isfinite(values)) && abs(diff(values))<=0.25, pair(side) = mean(values); end
    end
    good = isfinite(pair);
    if nnz(good)==1 || (all(good) && abs(diff(pair))<=0.1)
        prior(i) = pair(find(good,1,'last'));
    end
end
end
