function [pixels,z] = project_t16_camera(points,cameraParams)
% 相机坐标(mm)投影到原始畸变图像，像素从1开始。
K = double(cameraParams.IntrinsicMatrix');
radial = double(cameraParams.RadialDistortion(:)'); radial(end+1:3) = 0;
tangent = double(cameraParams.TangentialDistortion(:)'); tangent(end+1:2) = 0;
z = points(:,3); x = points(:,1)./z; y = points(:,2)./z;
r2 = x.^2+y.^2;
factor = 1+radial(1)*r2+radial(2)*r2.^2+radial(3)*r2.^3;
xd = x.*factor+2*tangent(1)*x.*y+tangent(2)*(r2+2*x.^2);
yd = y.*factor+tangent(1)*(r2+2*y.^2)+2*tangent(2)*x.*y;
pixels = [K(1,1)*xd+K(1,2)*yd+K(1,3),K(2,2)*yd+K(2,3)];
pixels(z<=0 | ~isfinite(z),:) = NaN;
end
