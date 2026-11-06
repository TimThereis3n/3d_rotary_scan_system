function outputDir = reconstruct_t16_group(request)
% 在独立工作区运行单视角脚本，各组的中间数组在返回后释放。
reconstructionRequest = request;
run(fullfile(fileparts(mfilename('fullpath')),'reconstruct_once.m'));
end
