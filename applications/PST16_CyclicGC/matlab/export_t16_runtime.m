function export_t16_runtime(calibrationFile,modelFile,outputFile)
% 一次性导出原生Windows运行参数；GUI重建不依赖MATLAB。
cal=load(calibrationFile,'cameraParams','info','R_all','t_all');
s=load(modelFile,'model');m=s.model;
assert(strcmp(cal.info.format,'pst16_cyclic_depth_v1') && cal.info.completed);
assert(strcmp(m.format,'pst16_continuous_forward_v1'));
assert(strcmpi(char(java.io.File(m.sourceCalibration).getCanonicalPath()), ...
    char(java.io.File(calibrationFile).getCanonicalPath())),'模型与标定不匹配。');
assert(isequal(double(m.imageSize),double(cal.info.imageSize)));
assert(~isfile(outputFile),'导出文件已存在，请选择新文件。');
digest=java.security.MessageDigest.getInstance('SHA-256');
fid=fopen(calibrationFile,'rb');assert(fid>=0);guard=onCleanup(@() fclose(fid));
while ~feof(fid), digest.update(fread(fid,1048576,'*uint8')); end
hash=lower(reshape(dec2hex(typecast(digest.digest(),'uint8'),2)',1,[]));clear guard;
file=fopen(outputFile,'w','n','UTF-8');assert(file>=0);guard=onCleanup(@() fclose(file));
fprintf(file,'%%YAML:1.0\n---\nformat: pst16_native_v1\ndepth_calibration_sha256: "%s"\n',hash);
scalar('image_width',cal.info.imageSize(2));scalar('image_height',cal.info.imageSize(1));
matrix('K',double(cal.cameraParams.IntrinsicMatrix'));
matrix('radial',double(cal.cameraParams.RadialDistortion(:)'));
matrix('tangential',double(cal.cameraParams.TangentialDistortion(:)'));
matrix('model_coeff',m.coeff(:));matrix('model_terms',double(m.terms));
matrix('pixel_center',m.pixelCenter(:)');matrix('pixel_scale',m.pixelScale(:)');
matrix('depth_bounds',m.depthBoundsMM(:)');matrix('board_roi',cal.info.boardCoverageROI(:)');
scalar('reference_depth_mm',m.referenceDepthMM);scalar('inverse_depth_scale',m.inverseDepthScale);
scalar('cycle_range_rad',m.cycleRangeRad);scalar('phase_search_margin',cal.info.phaseSearchMargin);
scalar('poly_order',cal.info.polyOrder);
names=fieldnames(cal.info.phaseOptions);
for i=1:numel(names), scalar(['phase_',names{i}],double(cal.info.phaseOptions.(names{i}))); end
normal=zeros(size(cal.R_all,3),3);distance=zeros(size(normal,1),1);
for i=1:size(normal,1)
    normal(i,:)=cal.R_all(3,:,i);distance(i)=cal.t_all(i,:)*normal(i,:)';
end
matrix('plane_normals',normal);matrix('plane_distances',distance);
fprintf('T16 native runtime: %s\n',outputFile);
    function scalar(name,value)
        fprintf(file,'%s: %.17g\n',name,double(value));
    end
    function matrix(name,value)
        fprintf(file,'%s: !!opencv-matrix\n   rows: %d\n   cols: %d\n   dt: d\n   data: [ ',name,size(value,1),size(value,2));
        a=value';a=a(:);
        for k=1:numel(a)
            if k>1,fprintf(file,', ');end
            fprintf(file,'%.17g',double(a(k)));
        end
        fprintf(file,' ]\n');
    end
end
