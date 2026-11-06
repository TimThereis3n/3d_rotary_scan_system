function [R,t,error] = refine_t16_board_pose(points,world,cameraParams)
% 原始畸变角点先去畸变求初值，再固定内参最小化原图重投影误差。
[R,t] = extrinsics(undistort_t16_pixels(points,cameraParams),world,cameraParams);
world3D = [world,zeros(size(world,1),1)];
initialR = R; initialT = t;
options = optimset('Display','off','MaxIter',2000,'MaxFunEvals',5000, ...
    'TolX',1e-10,'TolFun',1e-10);
objective = @(p) poseError(p,world3D,points,cameraParams,initialR,initialT);
initialError = objective(zeros(1,6));
[p,finalError,exitflag] = fminsearch(objective,zeros(1,6),options);
assert(exitflag>0 && isfinite(finalError) && finalError<=initialError+1e-8, ...
    '棋盘位姿优化未正常收敛。');
[~,R,t] = poseError(p,world3D,points,cameraParams,initialR,initialT);
projected = worldToImage(cameraParams,R,t,world3D,'ApplyDistortion',true);
error = sqrt(mean(sum((projected-points).^2,2)));
assert(abs(error^2*size(points,1)-finalError)<1e-5, ...
    '棋盘位姿优化与验收的投影坐标不一致。');
end

function [error,R,t] = poseError(p,world,points,camera,initialR,initialT)
w = 0.01*p(1:3);
skew = [0,-w(3),w(2);w(3),0,-w(1);-w(2),w(1),0];
R = initialR*expm(skew); t = initialT+p(4:6);
local = world*R+t;
if any(local(:,3)<=0), error=realmax; return; end
prediction = project_t16_camera(local,camera);
error = sum((prediction-points).^2,'all');
end
