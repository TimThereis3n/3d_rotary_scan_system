function [rmse, overlap, rejection] = validate_icp_candidate(source, target, R, t, opt)
% Independently validate row-vector rigid transforms; never trust solver RMSE.
rmse = Inf; overlap = 0; rejection = '';
if any(~isfinite(R(:))) || any(~isfinite(t(:))) || ...
        norm(R'*R-eye(3),'fro') > 1e-5 || abs(det(R)-1) > 1e-5
    rejection = 'Non-finite or non-rigid transform'; return;
end
if norm(t) > opt.maxTranslationMM
    rejection = 'Translation exceeds physical bound'; return;
end
moved = double(source)*R + t;
if any(~isfinite(moved(:))) || isempty(moved) || isempty(target)
    rejection = 'Empty or invalid transformed cloud'; return;
end
% Translation itself can be large when rotating around a distant camera origin.
% Check transformed geometry too, rather than assuming t is object displacement.
[~, forward] = knnsearch(double(target), moved);
[~, backward] = knnsearch(moved, double(target));
overlap = min(mean(forward <= opt.distanceMM), mean(backward <= opt.distanceMM));
if overlap < opt.minOverlap
    rejection = 'Insufficient bidirectional overlap'; return;
end
% Use a fixed fraction, not just arbitrarily few points that happened to match.
forward = sort(forward); backward = sort(backward);
nf = max(1,ceil(opt.minOverlap*numel(forward)));
nb = max(1,ceil(opt.minOverlap*numel(backward)));
rmse = sqrt((mean(forward(1:nf).^2)+mean(backward(1:nb).^2))/2);
if ~isfinite(rmse) || rmse > opt.maxRMSE
    rejection = 'Independent Euclidean RMSE exceeds limit';
end
end
