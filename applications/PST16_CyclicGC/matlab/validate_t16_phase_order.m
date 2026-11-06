function audit = validate_t16_phase_order(folder)
% 根据四步闭合关系检查两种16帧命名表，发现明确错位时停止而非输出碎点。
current = {'PS1.bmp','PS2.bmp','PS3.bmp','PS4.bmp'};
audit = score(current);
audit.status = 'named_phase_frames';
if audit.pixels<100 || audit.medianClosure<=0.15 || audit.passRatio>=0.5, return; end
alternatives = {{'PS3.bmp','PS4.bmp','GC5.bmp','GC5_inv.bmp'}, ...
    {'GC4_inv.bmp','GC5_inv.bmp','PS1.bmp','PS2.bmp'}};
for i = 1:numel(alternatives)
    if ~all(cellfun(@(name) isfile(fullfile(folder,name)),alternatives{i})), continue; end
    other = score(alternatives{i});
    if other.pixels>=100 && other.medianClosure<0.05 && other.passRatio>0.9 && other.passRatio>audit.passRatio+0.4
        error('pst16:FrameOrderMismatch', ...
            ['图像文件名与16帧烧录顺序不匹配。PS1~PS4闭合残差中位数%.4f，' ...
             '替代相移组合中位数%.4f。请校正文件对应，或让采集--frame-order与烧录表一致；不要把该组碎点当成重建结果。'], ...
             audit.medianClosure,other.medianClosure);
    end
end

    function result = score(names)
        values = cell(1,4);
        for j = 1:4, values{j} = sample(names{j}); end
        white = sample('White.bmp'); black = sample('Black.bmp');
        amp = 0.5*hypot(values{4}-values{2},values{1}-values{3});
        mask = white-black>=20 & amp>=8;
        for j = 1:4, mask = mask & values{j}<245; end
        closure = abs(values{1}+values{3}-values{2}-values{4})./max(4*amp,1);
        result = struct('pixels',nnz(mask),'medianClosure',median(closure(mask)), ...
            'passRatio',mean(closure(mask)<=0.2));
    end
    function image = sample(name)
        image = imread(fullfile(folder,name)); if ndims(image)==3, image = rgb2gray(image); end
        image = double(image(1:8:end,1:8:end));
    end
end
