function status = classify_t16_visibility(expected,observed,tolerance)
% 0未知，1一致，2落在其他视角的空域中，3被其他视角前景遮挡。
status = zeros(size(expected),'uint8');
valid = isfinite(expected) & isfinite(observed) & expected>0 & observed>0;
delta = expected-observed;
status(valid & abs(delta)<=tolerance) = 1;
status(valid & delta < -tolerance) = 2;
status(valid & delta > tolerance) = 3;
end
