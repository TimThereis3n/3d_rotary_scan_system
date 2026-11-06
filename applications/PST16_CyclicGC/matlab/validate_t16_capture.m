function validate_t16_capture(folder,frames)
% 核对完成协议、帧名和文件长度；16帧照片允许仅取前14帧作对照。
assert(isfolder(folder),'缺少视角：%s',folder);
marker = fullfile(folder,'capture.ready'); assert(isfile(marker),'缺少完整采集标记：%s',marker);
lines = splitlines(strtrim(fileread(marker))); header = strtrim(lines{1});
recorded = 14; if strcmp(header,'pst16_cyclic_gc5_capture_v1'), recorded = 16; end
assert(strcmp(header,'pst16_cyclic_gc4_capture_v1') || strcmp(header,'pst16_cyclic_gc5_capture_v1'),'未知采集协议。');
assert(ismember(frames,[14,16]) && (frames==14 || recorded==16),'16帧解码需要完整16帧采集。');
assert(numel(lines)==recorded+1,'采集标记帧数不符：%s',folder);
names = [{'Black.bmp','White.bmp'},arrayfun(@(i) sprintf('GC%d.bmp',i),1:4,'UniformOutput',false), ...
    arrayfun(@(i) sprintf('GC%d_inv.bmp',i),1:4,'UniformOutput',false), ...
    arrayfun(@(i) sprintf('PS%d.bmp',i),1:4,'UniformOutput',false)];
if recorded==16, names = [names,{'GC5.bmp','GC5_inv.bmp'}]; end
seen = cell(recorded,1);
for i = 2:numel(lines)
    fields = split(strtrim(lines{i})); assert(numel(fields)==2 && ismember(fields{1},names),'采集帧名不匹配。');
    seen{i-1} = fields{1};
    info = dir(fullfile(folder,fields{1}));
    assert(numel(info)==1 && ~info.isdir && info.bytes==str2double(fields{2}), ...
        '原图不完整或与完成标记不符：%s',folder);
end
assert(numel(unique(seen))==recorded && isempty(setdiff(names,seen)),'采集标记有重复或缺少图案。');
end
