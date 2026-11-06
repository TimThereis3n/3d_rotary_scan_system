function run_t16_process(args,cancelFile)
% 逐参数启动子进程，避免路径空格及命令拼接改变参数含义。
assert(isfile(args{1}),'找不到程序：%s',args{1});
if nargin<2, cancelFile = ''; end
commands = java.util.ArrayList();
for i = 1:numel(args), commands.add(char(args{i})); end
builder = java.lang.ProcessBuilder(commands);
runtimeFile = fullfile(fileparts(fileparts(args{1})),'runtime_directories.txt');
if isfile(runtimeFile)
    folders = strsplit(strtrim(fileread(runtimeFile)),';'); folders = folders(~cellfun(@isempty,folders));
    assert(all(cellfun(@isfolder,folders)),'子进程运行库目录已失效：%s',runtimeFile);
    environment = builder.environment(); inherited = char(environment.get('PATH'));
    if isempty(inherited), inherited = char(environment.get('Path')); end
    environment.put('PATH',[strjoin(folders,pathsep),pathsep,inherited]);
end
builder.redirectErrorStream(true);
process = builder.start();
guard = onCleanup(@() stopProcess(process,cancelFile));
reader = java.io.BufferedReader(java.io.InputStreamReader(process.getInputStream(),'UTF-8'));
lines = reader.lines().iterator();
while lines.hasNext()
    fprintf('%s\n',char(lines.next())); drawnow;
end
code = process.waitFor();
assert(code==0,'子进程失败，退出码%d；请查看上方日志。',code);
end

function stopProcess(process,cancelFile)
if ~process.isAlive(), return; end
if ~isempty(cancelFile)
    file = fopen(cancelFile,'w'); if file>=0, fclose(file); end
    process.waitFor(int64(30),java.util.concurrent.TimeUnit.SECONDS);
end
if process.isAlive(), process.destroy(); end
end
