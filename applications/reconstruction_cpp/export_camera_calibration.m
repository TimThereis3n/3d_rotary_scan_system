function outputFile = export_camera_calibration(inputFile, outputFile)
% Export cameraParameters to the OpenCV YAML schema used by ICP_reconstruction.
% Run from MATLAB with:
%   export_camera_calibration
% or pass the input MAT-file and output YAML paths explicitly.

scriptDirectory = fileparts(mfilename('fullpath'));
applicationsDirectory = fileparts(scriptDirectory);
if nargin < 1 || isempty(inputFile)
    inputFile = fullfile(applicationsDirectory, 'reconstruction_matlab', 'cameraParams.mat');
end
if nargin < 2 || isempty(outputFile)
    outputFile = fullfile(scriptDirectory, 'camera_calibration.yml');
end

assert(isfile(inputFile), 'Camera calibration file does not exist: %s', inputFile);
loaded = load(inputFile, 'cameraParams');
assert(isfield(loaded, 'cameraParams'), 'MAT-file does not contain cameraParams.');
cameraParams = loaded.cameraParams;

imageSize = double(cameraParams.ImageSize(:));
assert(numel(imageSize) == 2 && all(isfinite(imageSize)) && all(imageSize > 0), ...
    'cameraParams.ImageSize must contain [height width].');
height = imageSize(1);
width = imageSize(2);

% MATLAB stores IntrinsicMatrix transposed relative to the conventional K.
intrinsic = double(cameraParams.IntrinsicMatrix');
assert(isequal(size(intrinsic), [3 3]) && all(isfinite(intrinsic(:))), ...
    'cameraParams.IntrinsicMatrix is invalid.');
radial = double(cameraParams.RadialDistortion(:)');
tangential = double(cameraParams.TangentialDistortion(:)');
assert(numel(radial) <= 3 && numel(tangential) <= 2, ...
    'This exporter supports up to three radial and two tangential coefficients.');
radial(end + 1:3) = 0;
tangential(end + 1:2) = 0;
assert(all(isfinite(radial)) && all(isfinite(tangential)), ...
    'Camera distortion coefficients must be finite.');

outputDirectory = fileparts(outputFile);
if ~isempty(outputDirectory) && ~isfolder(outputDirectory)
    mkdir(outputDirectory);
end
file = fopen(outputFile, 'w');
assert(file >= 0, 'Could not open output YAML: %s', outputFile);
cleanup = onCleanup(@() fclose(file));
fprintf(file, '%%YAML:1.0\n---\n');
fprintf(file, 'image_width: %d\nimage_height: %d\n', width, height);
writeMatrix(file, 'intrinsic_matrix', intrinsic);
writeMatrix(file, 'radial_distortion', radial);
writeMatrix(file, 'tangential_distortion', tangential);
clear cleanup;

% Read the written document back and reject a truncated export.
written = fileread(outputFile);
assert(contains(written, 'image_width:') && contains(written, 'image_height:') && ...
    contains(written, 'intrinsic_matrix: !!opencv-matrix') && ...
    contains(written, 'radial_distortion: !!opencv-matrix') && ...
    contains(written, 'tangential_distortion: !!opencv-matrix'), ...
    'Exported YAML is incomplete.');
fprintf('Exported camera calibration: %s\n', outputFile);
fprintf('Image size: %d x %d\n', width, height);
fprintf('K =\n'); disp(intrinsic);
fprintf('Radial distortion = '); disp(radial);
fprintf('Tangential distortion = '); disp(tangential);
end

function writeMatrix(file, name, values)
values = double(values);
if isvector(values)
    values = reshape(values, 1, []);
end
fprintf(file, '%s: !!opencv-matrix\n', name);
fprintf(file, '   rows: %d\n   cols: %d\n   dt: d\n   data: [', size(values, 1), size(values, 2));
for row = 1:size(values, 1)
    for column = 1:size(values, 2)
        if row ~= 1 || column ~= 1
            fprintf(file, ', ');
        end
        fprintf(file, '%.17g', values(row, column));
    end
end
fprintf(file, ']\n');
end
