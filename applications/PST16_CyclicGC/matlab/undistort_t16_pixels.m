function points = undistort_t16_pixels(points,cameraParams)
% 标定与反投影共用同一套径向、切向去畸变。
K = double(cameraParams.IntrinsicMatrix');
radial = double(cameraParams.RadialDistortion(:)'); radial(end+1:3) = 0;
tangent = double(cameraParams.TangentialDistortion(:)'); tangent(end+1:2) = 0;
yd = (points(:,2)-K(2,3))/K(2,2);
xd = (points(:,1)-K(1,3)-K(1,2)*yd)/K(1,1);
x = xd; y = yd;
for i = 1:8
    r2 = x.^2+y.^2;
    factor = 1+radial(1)*r2+radial(2)*r2.^2+radial(3)*r2.^3;
    dx = 2*tangent(1)*x.*y+tangent(2)*(r2+2*x.^2);
    dy = tangent(1)*(r2+2*y.^2)+2*tangent(2)*x.*y;
    x = (xd-dx)./factor; y = (yd-dy)./factor;
end
points = [K(1,1)*x+K(1,2)*y+K(1,3),K(2,2)*y+K(2,3)];
end
