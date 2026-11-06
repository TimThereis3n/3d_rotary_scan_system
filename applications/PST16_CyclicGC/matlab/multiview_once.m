if ~exist('multiviewRequest','var'), clear; clc; end

%% 参数
scriptDir = fileparts(mfilename('fullpath'));
repoDir = fileparts(fileparts(fileparts(scriptDir)));
mode = 'plan'; % plan、capture、reconstruct、register-fuse、full
frameCount = 16; % 14四位全周期，16五位半周期；必须匹配烧录表
frameOrder = 'grouped'; % 16帧按5正码、5反码、4相移；旧追加顺序选append
scanName = 'david16_trial';
captureRoot = fullfile(scriptDir,'..','image_saved','multiview',scanName);
outputRoot = fullfile(scriptDir,'results',['multiview_',char(datetime('now','Format','yyyyMMdd_HHmmss_SSS'))]);
reconstructionRoot = ''; % register-fuse模式填已有多视角结果目录
captureExe = fullfile(repoDir,'applications','rotary_scan','build','Release','rotary_scan.exe');
registrationExe = fullfile(repoDir,'applications','reconstruction_cpp','build','Release','ICP_reconstruction.exe');
calibrationFile = fullfile(scriptDir,'depth_results','calibration_20261103_170820_289','depth_calibration_t16_cyclic.mat');
continuousModelFile = fullfile(scriptDir,'depth_results','continuous_mapping','continuous_model_s9_q1.mat');
platformPort = 'COM3';
exposureUs = 60000; ledMa = 390;
panSpeed = 75; panDurationMS = 400; settleMS = 1500; tiltOffsetDeg = 15;
fullPhaseRecovery = true; % false时关闭较耗时的二维曲面恢复
icpVoxelMM = 0.75;
registrationPolicy = 'exhaustive'; % nearest-accepted快速，exhaustive增加候选并尝试全局位姿优化
savePairDiagnostics = false; % 大量候选点云默认不导出；数值验收仍保存在scan_run.json
minimumOverlap = 0.65; maximumRMSEMM = 0.5;
checkLoopClosure = true;
loopOptions = struct('voxelMM',0.75,'distanceMM',2,'trimFraction',0.35,'minOverlap',0.3,'maxRMSEMM',1.0);
fusionMode = 'visibility'; % legacy只复用原融合；visibility增加多视角深度验证
fusionOptions = struct('toleranceMM',1.0,'minSupportPositions',2, ...
    'minConflictPositions',2,'voxelMM',0.2,'blockPoints',60000);

if exist('multiviewRequest','var')
    allowed = {'mode','frameCount','frameOrder','scanName','captureRoot','outputRoot','reconstructionRoot', ...
        'captureExe','registrationExe','calibrationFile','continuousModelFile','platformPort', ...
        'exposureUs','ledMa','panSpeed','panDurationMS','settleMS','tiltOffsetDeg', ...
        'fullPhaseRecovery','icpVoxelMM','registrationPolicy','savePairDiagnostics', ...
        'minimumOverlap','maximumRMSEMM','checkLoopClosure','loopOptions','fusionMode','fusionOptions'};
    fields = fieldnames(multiviewRequest);
    for i = 1:numel(fields)
        name = fields{i}; assert(ismember(name,allowed),'未知多视角参数：%s',name);
        eval([name,' = multiviewRequest.(name);']);
    end
    if isfield(multiviewRequest,'scanName') && ~isfield(multiviewRequest,'captureRoot')
        captureRoot = fullfile(scriptDir,'..','image_saved','multiview',scanName);
    end
    clear multiviewRequest;
end

assert(ismember(mode,{'plan','capture','reconstruct','register-fuse','full'}),'未知运行模式。');
assert(ismember(frameCount,[14,16]),'帧数必须是14或16。');
assert(ismember(fusionMode,{'legacy','visibility'}),'未知融合模式。');
assert(ismember(registrationPolicy,{'nearest-accepted','exhaustive'}),'未知配准策略。');
patternSet = 't16-gc4'; if frameCount==16, patternSet = 't16-gc5'; end
cancelFile = fullfile(outputRoot,'cancel.request');
captureArgs = {captureExe,'--mode','trigger','--pattern-set',patternSet,'--frames',num2str(frameCount), ...
    '--groups','24','--port',platformPort,'--exposure-us',num2str(exposureUs),'--led-ma',num2str(ledMa), ...
    '--pan-speed',num2str(panSpeed),'--pan-ms',num2str(panDurationMS),'--settle-ms',num2str(settleMS), ...
    '--tilt-offset',num2str(tiltOffsetDeg),'--output',captureRoot,'--cancel-file',cancelFile,'--frame-order',frameOrder};
fprintf('模式=%s，帧数=%d，采集目录=%s\n',mode,frameCount,captureRoot);
if strcmp(mode,'plan')
    run_t16_process([captureArgs,{'--dry-run'}]);
    fprintf('计划已检查；尚未连接设备。需要采集时把顶部mode改为capture或full。\n');
    return;
end
assert(~isfolder(outputRoot),'结果目录已存在，请换一个输出目录。');
mkdir(outputRoot);
config = struct('mode',mode,'frameCount',frameCount,'frameOrder',frameOrder,'captureRoot',captureRoot, ...
    'calibrationFile',calibrationFile,'continuousModelFile',continuousModelFile,'fusionOptions',fusionOptions, ...
    'registrationPolicy',registrationPolicy,'minimumOverlap',minimumOverlap,'maximumRMSEMM',maximumRMSEMM, ...
    'icpVoxelMM',icpVoxelMM,'loopOptions',loopOptions,'fullPhaseRecovery',fullPhaseRecovery, ...
    'savePairDiagnostics',savePairDiagnostics,'reconstructionRoot',reconstructionRoot);
save(fullfile(outputRoot,'run_config.mat'),'config');
diary(fullfile(outputRoot,'run.log')); diaryGuard = onCleanup(@() diary('off'));
if ismember(mode,{'capture','full'})
    run_t16_process(captureArgs,cancelFile);
    if strcmp(mode,'capture'), fprintf('24组采集完成：%s\n',captureRoot); diary off; clear diaryGuard; return; end
end
schedule = readtable(fullfile(captureRoot,'capture_schedule.csv'),'TextType','string');
ids = str2double(string(schedule.group)); actual = schedule(~isnan(ids),:);
assert(height(actual)==24 && isequal(sort(str2double(string(actual.group))), (1:24)'), ...
    '需要原24姿态流程的完整capture_schedule.csv。');
assert(numel(unique(actual.position))==8,'需要8个方位、每个方位3个俯仰。');
assert(all(ismember(actual.position,0:7)) && all(accumarray(actual.position+1,1,[8,1])==3), ...
    '姿态计划必须包含0至7方位，每个方位恰好3组。');
if ~strcmp(mode,'register-fuse')
    reconstructionRoot = outputRoot;
    localRoot = fullfile(reconstructionRoot,'local_clouds'); mkdir(localRoot);
    for id = 1:24, validate_t16_capture(fullfile(captureRoot,sprintf('group_%03d',id)),frameCount); end
    for id = 1:24
        name = sprintf('group_%03d',id); inputDir = fullfile(captureRoot,name);
        request = struct('inputDir',inputDir,'frameCount',frameCount,'calibrationFile',calibrationFile, ...
            'continuousMappingModelFile',continuousModelFile,'outputDir',fullfile(reconstructionRoot,'groups',name), ...
            'showDiagnostics',false,'surfaceRefineMaxShiftMM',0,'previewMaxGapPx',0,'writeRawCloud',false);
        if ~fullPhaseRecovery, request.continuousQuadraticRadii = []; end
        fprintf('[Reconstruct] %d/24 %s\n',id,name);
        groupOutput = reconstruct_t16_group(request);
        localFile = fullfile(localRoot,[name,'_postprocessed_local.ply']);
        movefile(fullfile(groupOutput,'cloud_continuous.ply'),localFile);
        fprintf('[LocalCloud] %s\n',localFile);
    end
else
    assert(isfolder(reconstructionRoot),'请指定已有重建结果目录reconstructionRoot。');
    localRoot = fullfile(reconstructionRoot,'local_clouds');
end
registrationRoot = fullfile(outputRoot,'registration');
args = {registrationExe,'--full-scan','--input',captureRoot,'--local-cloud-dir',localRoot, ...
    '--calibration',calibrationFile, ...
    '--expected-groups','24','--output',registrationRoot,'--registration-mode','free', ...
    '--reference-policy',registrationPolicy,'--icp-voxel-mm',num2str(icpVoxelMM), ...
    '--min-overlap',num2str(minimumOverlap),'--max-rmse',num2str(maximumRMSEMM), ...
    '--no-multiview-filter','--no-save-group-pointclouds','--no-save-coarse-pointclouds', ...
    '--final-fusion-voxel-mm',num2str(fusionOptions.voxelMM),'--cancel-file',cancelFile};
if ~savePairDiagnostics, args = [args,{'--no-registration-diagnostics'}]; end
run_t16_process(args,cancelFile);
reportFile = fullfile(registrationRoot,'scan_run.json');
report = jsondecode(fileread(reportFile));
assert(report.complete && report.finalized && report.registeredCount==24, ...
    '24组未全部通过配准验收，已保留诊断，不执行最终融合。');
if checkLoopClosure
    loop = check_t16_loop(reportFile,localRoot,captureRoot,registrationRoot,loopOptions);
    assert(loop.passed,'首尾方位几何一致性未通过，保留诊断，不执行最终融合。');
end
if strcmp(fusionMode,'visibility')
    fuse_t16_multiview(reportFile,reconstructionRoot,captureRoot,calibrationFile, ...
        fullfile(outputRoot,'fusion'),fusionOptions);
end
fprintf('多视角处理完成：%s\n',outputRoot);
diary off; clear diaryGuard;
