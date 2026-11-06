function outputRoot = run_t16_multiview(request)
% 命令行/GUI传参数时使用；直接运行multiview_once仍使用其顶部参数。
multiviewRequest = request;
run(fullfile(fileparts(mfilename('fullpath')),'multiview_once.m'));
end
