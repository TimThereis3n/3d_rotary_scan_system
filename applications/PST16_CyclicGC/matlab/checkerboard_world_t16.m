function [world,axisSpacing] = checkerboard_world_t16(points,unitWorld,squareSize)
% 本批棋盘纸横向在图像中近水平；局部棋盘编号可以旋转90度。
% 标量保持原正方形规则；二元向量为纸张[横向,纵向]的实测格距。
if isscalar(squareSize)
    axisSpacing = [squareSize,squareSize];
else
    basis = [unitWorld,ones(size(unitWorld,1),1)]\points;
    if abs(basis(1,1))>=abs(basis(1,2))
        axisSpacing = squareSize(:)';
    else
        axisSpacing = fliplr(squareSize(:)');
    end
end
world = unitWorld.*axisSpacing;
end
