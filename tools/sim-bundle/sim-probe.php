<?php
// Probes a PHP web server for what the Hades' Star simulator needs there: whether PHP may start processes, whether the
// bundled harness runs, the CPU, memory and time limits, what is writable (the simulator should write nothing), and,
// with ?stream=<seconds>, whether a long response streams through to the browser. It runs only fixed commands and
// writes nothing. It goes in the web root (public/); to test the harness, unzip hades-sim.zip beside public/ (outside the
// web root, so nothing in it can be downloaded) or next to this file. Open it over HTTPS.

header('Content-Type: text/plain; charset=utf-8');
header('Cache-Control: no-store');
header('X-Accel-Buffering: no');

$stream = isset($_GET['stream']) ? max(1, min(600, (int) $_GET['stream'])) : 0;
if ($stream > 0) {
    // One line a second: if the lines arrive one by one, responses stream; if all arrive at the end, something buffers.
    // If the response stops early, a time limit or proxy ended it.
    @set_time_limit($stream + 30);
    @ini_set('output_buffering', 'off');
    @ini_set('zlib.output_compression', '0');
    while (ob_get_level() > 0) {
        ob_end_flush();
    }
    $start = microtime(true);
    for ($second = 1; $second <= $stream; $second++) {
        echo sprintf("%d s of %d (%.1f s since the request began)\n", $second, $stream, microtime(true) - $start);
        flush();
        sleep(1);
    }
    echo "done\n";
    exit;
}

function line($label, $value)
{
    echo str_pad($label, 34) . (is_bool($value) ? ($value ? 'yes' : 'no') : $value) . "\n";
}

function heading($text)
{
    echo "\n== $text\n";
}

function available($name)
{
    $disabled = array_map('trim', explode(',', (string) ini_get('disable_functions')));
    return function_exists($name) && !in_array($name, $disabled, true);
}

// Runs a fixed command with a time limit and returns [exit code, output]; no part of it comes from the request.
function run(array $command, $seconds = 20)
{
    if (!available('proc_open')) {
        return [null, 'proc_open is not available'];
    }
    $pipes = [];
    $process = @proc_open($command, [0 => ['pipe', 'r'], 1 => ['pipe', 'w'], 2 => ['pipe', 'w']], $pipes);
    if (!is_resource($process)) {
        return [null, 'could not start'];
    }
    fclose($pipes[0]);
    stream_set_blocking($pipes[1], false);
    stream_set_blocking($pipes[2], false);
    $output = '';
    $start = microtime(true);
    while (true) {
        $output .= stream_get_contents($pipes[1]) . stream_get_contents($pipes[2]);
        $status = proc_get_status($process);
        if (!$status['running']) {
            $output .= stream_get_contents($pipes[1]) . stream_get_contents($pipes[2]);
            break;
        }
        if (microtime(true) - $start > $seconds) {
            proc_terminate($process, 9);
            $output .= "\n(stopped after $seconds s)";
            break;
        }
        usleep(50000);
    }
    fclose($pipes[1]);
    fclose($pipes[2]);
    proc_close($process);
    return [$status['exitcode'], trim($output)];
}

function file_line($path, $pattern = null)
{
    if (!@is_readable($path)) {
        return 'not readable';
    }
    $text = trim((string) @file_get_contents($path));
    if ($pattern === null) {
        return $text;
    }
    return preg_match($pattern, $text, $match) ? trim($match[0]) : 'not found';
}

// The unzipped bundle, beside the web root or next to this file: whether its harness starts here, and whether the
// flare-up's saves are there.
function probe_harness(array $places)
{
    $found = array_values(array_filter($places, function ($bundle) {
        return file_exists($bundle . '/harness/Harness');
    }));
    if (!$found) {
        line('hades-sim/', 'not found in ' . implode(' or ', $places) . ' (unzip hades-sim.zip there to test the harness)');
        return;
    }
    $bundle = $found[0];
    $harness = $bundle . '/harness/Harness';
    line('hades-sim/', $bundle);
    line('Harness', 'found, ' . (is_executable($harness) ? 'executable' : 'NOT executable (chmod +x needed)'));
    // With no arguments it prints its usage and exits 2: that it gets that far shows the .NET runtime starts here.
    $start = microtime(true);
    list($code, $output) = run([$harness], 60);
    line('runs', sprintf('exit %s in %.1f s', var_export($code, true), microtime(true) - $start));
    echo substr((string) $output, 0, 600) . "\n";
    line('flare-up pack', file_exists($bundle . '/hades-captures/flare-sim/pack/pack.json') ? 'found' : 'not found');
}

echo "Hades' Star simulator probe, " . gmdate('Y-m-d H:i:s') . " UTC\n";

heading('PHP');
line('version', PHP_VERSION);
line('server API', PHP_SAPI);
line('max_execution_time', ini_get('max_execution_time'));
line('memory_limit', ini_get('memory_limit'));
line('output_buffering', var_export(ini_get('output_buffering'), true));
line('zlib.output_compression', var_export(ini_get('zlib.output_compression'), true));
line('open_basedir', ini_get('open_basedir') ?: '(none)');
line('disable_functions', ini_get('disable_functions') ?: '(none)');
foreach (['proc_open', 'exec', 'shell_exec', 'popen', 'set_time_limit', 'ignore_user_abort', 'fastcgi_finish_request'] as $name) {
    line("  $name", available($name));
}
line('server software', isset($_SERVER['SERVER_SOFTWARE']) ? $_SERVER['SERVER_SOFTWARE'] : '(unknown)');
line('https', !empty($_SERVER['HTTPS']) && $_SERVER['HTTPS'] !== 'off' ? 'yes' : (isset($_SERVER['HTTP_X_FORWARDED_PROTO']) ? 'forwarded as ' . $_SERVER['HTTP_X_FORWARDED_PROTO'] : 'no'));

heading('System');
line('uname', php_uname('a'));
line('os', file_line('/etc/os-release', '/^PRETTY_NAME=.*$/m'));
line('cpus (cpuinfo)', substr_count((string) @file_get_contents('/proc/cpuinfo'), "\nprocessor") + (strpos((string) @file_get_contents('/proc/cpuinfo'), 'processor') === 0 ? 1 : 0));
line('cgroup cpu.max', file_line('/sys/fs/cgroup/cpu.max'));
line('MemTotal', file_line('/proc/meminfo', '/^MemTotal:.*$/m'));
line('MemAvailable', file_line('/proc/meminfo', '/^MemAvailable:.*$/m'));
line('cgroup memory.max', file_line('/sys/fs/cgroup/memory.max'));
line('cgroup v1 memory limit', file_line('/sys/fs/cgroup/memory/memory.limit_in_bytes'));

heading('Files (the simulator should write nothing; this only checks)');
$here = __DIR__;
foreach (array_unique([$here, dirname($here), sys_get_temp_dir(), '/tmp', '/dev/shm']) as $path) {
    $free = @disk_free_space($path);
    line($path, (is_dir($path) ? 'exists' : 'missing') . (is_dir($path) ? (is_writable($path) ? ', writable' : ', read-only') : '')
        . ($free !== false ? sprintf(', %.1f GB free', $free / 1e9) : ''));
}

heading('Commands');
foreach ([['uname', '-m'], ['ldd', '--version'], ['python3', '--version'], ['sh', '-c', 'ulimit -a']] as $command) {
    list($code, $output) = run($command);
    $first = strtok((string) $output, "\n");
    line(implode(' ', $command), ($code === null ? '' : "exit $code: ") . ($command[0] === 'sh' ? "\n" . $output : $first));
}

heading('The bundled harness');
probe_harness([dirname($here) . '/hades-sim', $here . '/hades-sim']);

echo "\nNext: open this page with ?stream=60 and note whether the lines arrive one by one and whether it reaches \"done\".\n";
