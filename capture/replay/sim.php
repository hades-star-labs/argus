<?php
// The simulator's server on a PHP host that keeps nothing between requests and cannot open a port. Each POST runs the bundled harness once in its stateless mode
// (harness/Stateless.cs) and answers with what it computed; the page (sim-stateless.js) keeps the saves and
// chains the requests. Nothing is written to disk. The harness, its data and the flare-up's packs are in hades-sim/
// beside the web root, so none of it can be downloaded.
//
// POST body: {"run": {"pack": "<pack folder>", "visit": <n>, "seconds": <s>, "seed": <n>, "bs": <n>, "fixes": "<names>",
//                     "bases": {"<base id>": ["<weapon>", ...]}, "loadout": ["<slot>:<module>:<level>", ...],
//                     "spawnLoadout": [...], "shipLoadouts": {"<ship id>": ["<slot>:<module>:<level>", ...]},
//                     "othersRecorded": <true for other players' recorded commands after the takeover>},
//             "request": {the harness's stateless request}}
// Answer: {"exit": <code>, "seconds": <wall time>, "log": "<the end of the harness's log>", "result": <the harness's
// JSON, or null>}, or {"error": "<reason>"} for a request it does not run. A GET reports whether the bundle is in place.

const LEVEL = 11;
// The command sim_serve.py starts for a recorded flare-up takeover (Run.__init__ with --harness), less the files.
const STRATEGY = 'generated/check-newmaps-planets';
const MAP_ARGS = ['--support', 'off'];
const QUANTUM_SECONDS = 86400;
// Seconds of computing a request may ask for, inside the host's max_execution_time with room for the harness's start.
const MAX_BUDGET_SECONDS = 60;
const KILL_AFTER_SECONDS = 110;
const LOG_BYTES = 6000;

$bundle = dirname(__DIR__, 2) . '/hades-sim';
$harness = "$bundle/harness/Harness";
$data = "$bundle/data";

header('Content-Type: application/json; charset=utf-8');
header('Cache-Control: no-store');

function answer(array $value, int $status = 200)
{
    http_response_code($status);
    echo json_encode($value, JSON_UNESCAPED_SLASHES);
    exit;
}

function ready_harness(string $harness): ?string
{
    if (!is_file($harness)) {
        return "no harness at $harness: unzip hades-sim.zip in the folder that holds public/";
    }
    if (!is_executable($harness) && !@chmod($harness, 0755)) {
        return "the harness at $harness is not executable and cannot be made so";
    }
    return null;
}

if ($_SERVER['REQUEST_METHOD'] !== 'POST') {
    $packs = array_map('basename', glob("$bundle/flare-sim/pack*", GLOB_ONLYDIR) ?: []);
    answer(['harness' => ready_harness($harness) ?? 'ready', 'packs' => $packs]);
}

$body = json_decode((string) file_get_contents('php://input'), true);
if (!is_array($body) || !is_array($body['run'] ?? null) || !is_array($body['request'] ?? null)) {
    answer(['error' => 'the body needs "run" and "request"'], 400);
}
$run = $body['run'];
$request = $body['request'];

$pack = (string) ($run['pack'] ?? '');
if (!preg_match('/^pack(-session-\d{8}-\d{6}-\d+)?$/', $pack) || !is_file("$bundle/flare-sim/$pack/pack.json")) {
    answer(['error' => "no pack $pack"], 400);
}
$names = '/^[A-Za-z0-9_]+$/';
$slot = '/^\d{1,2}:[A-Za-z0-9_]*:\d{1,2}$/';
$visit = (int) ($run['visit'] ?? 0);
$seconds = (float) ($run['seconds'] ?? -1);
$fixes = (string) ($run['fixes'] ?? '');
if ($visit < 1 || $seconds < 0 || !preg_match('/^[A-Za-z,]*$/', $fixes)) {
    answer(['error' => 'bad visit, seconds or fixes'], 400);
}
$bases = [];
foreach ((array) ($run['bases'] ?? []) as $base => $weapons) {
    $weapons = array_map('strval', (array) $weapons);
    if (!preg_match('/^\d+$/', (string) $base) || count(preg_grep($names, $weapons)) !== count($weapons)) {
        answer(['error' => "bad weapons for base $base"], 400);
    }
    $bases[] = $base . ':' . implode(',', $weapons);
}
$loadouts = [];
foreach (['loadout' => '--loadout', 'spawnLoadout' => '--spawn-loadout'] as $key => $flag) {
    $entries = array_map('strval', (array) ($run[$key] ?? []));
    if (count(preg_grep($slot, $entries)) !== count($entries)) {
        answer(['error' => "bad $key"], 400);
    }
    if ($entries) {
        array_push($loadouts, $flag, implode(',', $entries));
    }
}
$refits = [];
foreach ((array) ($run['shipLoadouts'] ?? []) as $ship => $entries) {
    $entries = array_map('strval', (array) $entries);
    if (!preg_match('/^\d+$/', (string) $ship) || !$entries || count(preg_grep($slot, $entries)) !== count($entries)) {
        answer(['error' => "bad loadout for ship $ship"], 400);
    }
    $refits[] = $ship . '=' . implode(',', $entries);
}
if ($refits) {
    array_push($loadouts, '--ship-loadouts', implode(';', $refits));
}
$request['budget'] = max(1, min(MAX_BUDGET_SECONDS, (float) ($request['budget'] ?? 30)));

$problem = ready_harness($harness);
if ($problem !== null) {
    answer(['error' => $problem], 500);
}
$spawns = "$data/spawn-plans/drs" . LEVEL . '.json';
$command = array_merge(
    [$harness, 'run', $data, (string) LEVEL, '1', (string) (int) ($run['seed'] ?? 12345), '--ships', '1',
     '--strategies', "$data/strategies/drs/" . STRATEGY . '.json'],
    is_file($spawns) ? ['--spawns', $spawns] : [],
    MAP_ARGS,
    ['--bs', (string) (int) ($run['bs'] ?? 7), '--pack', "$bundle/flare-sim/$pack/pack.json",
     '--takeover', $visit . ':' . sprintf('%.3F', $seconds), '--cap', (string) QUANTUM_SECONDS],
    $bases ? ['--base-weapons', implode(';', $bases)] : [],
    $loadouts,
    empty($run['othersRecorded']) ? [] : ['--others-recorded', '1'],
    $fixes !== '' ? ['--fix', $fixes] : [],
    // Other players' names as the recording shows them, anonymous (sim_serve.py Recording).
    is_file("$bundle/flare-sim/player-names.json") ? ['--names', "$bundle/flare-sim/player-names.json"] : [],
    ['--stateless', '1']
);
// The .NET runtime would otherwise open a diagnostics socket in the temporary folder.
$environment = ['PATH' => '/usr/bin:/bin', 'HOME' => sys_get_temp_dir(), 'DOTNET_EnableDiagnostics' => '0', 'DOTNET_gcServer' => '0',
                'DOTNET_TieredPGO' => '0', 'DOTNET_CLI_TELEMETRY_OPTOUT' => '1'];

@set_time_limit(KILL_AFTER_SECONDS + 10);
$start = microtime(true);
$pipes = [];
$process = proc_open($command, [0 => ['pipe', 'r'], 1 => ['pipe', 'w'], 2 => ['pipe', 'w']], $pipes, $bundle, $environment);
if (!is_resource($process)) {
    answer(['error' => 'the harness could not be started'], 500);
}
// Standard input, output and error together, so neither side waits on a full pipe: the request can be larger than a
// pipe holds, and so can the result.
$input = json_encode($request, JSON_UNESCAPED_SLASHES);
$output = '';
$log = '';
$open = [1 => $pipes[1], 2 => $pipes[2]];
foreach ($pipes as $pipe) {
    stream_set_blocking($pipe, false);
}
$stdin = $pipes[0];
while ($open) {
    $read = array_values($open);
    $write = $stdin !== null ? [$stdin] : [];
    $except = null;
    if (@stream_select($read, $write, $except, 0, 200000) === false) {
        break;
    }
    if ($write) {
        $written = fwrite($stdin, substr($input, 0, 65536));
        $input = substr($input, $written === false ? 0 : $written);
        if ($input === '' || $written === false) {
            fclose($stdin);
            $stdin = null;
        }
    }
    foreach ($open as $number => $pipe) {
        $chunk = fread($pipe, 1 << 20);
        if ($chunk !== false && $chunk !== '') {
            if ($number === 1) {
                $output .= $chunk;
            } else {
                $log = substr($log . $chunk, -LOG_BYTES);
            }
        }
        if (feof($pipe)) {
            fclose($pipe);
            unset($open[$number]);
        }
    }
    if (microtime(true) - $start > KILL_AFTER_SECONDS) {
        proc_terminate($process, 9);
        $log .= "\n(stopped after " . KILL_AFTER_SECONDS . " s)";
        break;
    }
}
if ($stdin !== null) {
    fclose($stdin);
}
$exit = proc_close($process);

// The result goes in as the harness wrote it; a run cut short leaves no closing brace and gives none.
$output = trim($output);
$whole = $output !== '' && $output[0] === '{' && substr($output, -1) === '}';
if (extension_loaded('zlib') && !ini_get('zlib.output_compression')) {
    ob_start('ob_gzhandler');
}
echo '{"exit":' . (int) $exit . ',"seconds":' . round(microtime(true) - $start, 1) . ',"log":' . json_encode($log, JSON_UNESCAPED_SLASHES | JSON_INVALID_UTF8_SUBSTITUTE)
    . ',"result":' . ($whole ? $output : 'null') . '}';
