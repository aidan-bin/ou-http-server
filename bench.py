#!/usr/bin/env python3
import argparse
import os
import platform
import re
import shutil
import statistics
import subprocess
import sys
import tempfile
import time


def run(cmd):
	print("+", " ".join(cmd))
	subprocess.run(cmd, check=True)


def pinned(cmd, cpus):
	# Keeps the server and wrk off each other's cores
	if shutil.which("taskset") and os.cpu_count() >= 8:
		return ["taskset", "-c", cpus, *cmd]
	return cmd


def wrk(args, seconds):
	url = f"http://127.0.0.1:8080{args.path}"
	cmd = ["wrk", f"-t{args.threads}", f"-c{args.conns}", f"-d{seconds}s", "--latency", url]
	return pinned(cmd, "4-7")


def to_ms(text):
	number, unit = re.fullmatch(r"([\d.]+)(us|ms|s)", text).groups()
	return float(number) * {"us": 0.001, "ms": 1, "s": 1000}[unit]


def parse(out):
	if "Non-2xx" in out:
		sys.exit(f"wrk got error responses; check the path\n{out}")
	rps = float(re.search(r"Requests/sec:\s+([\d.]+)", out)[1])
	p50 = re.search(r"^\s+50%\s+(\S+)$", out, re.M)[1]
	p99 = re.search(r"^\s+99%\s+(\S+)$", out, re.M)[1]
	return rps, to_ms(p50), to_ms(p99)


def profile(pid, seconds, svg):
	raw = svg.removesuffix(".svg") + ".raw"
	if sys.platform == "darwin":
		run(["sample", str(pid), str(seconds), "-f", raw])
		collapse = f"stackcollapse-sample.awk {raw}"
	else:
		# Docker on Apple silicon has no PMU, so sample on cpu-clock rather than cycles
		run(["perf", "record", "-e", "cpu-clock", "-F", "499", "-g", "-p", str(pid),
		     "-o", raw, "--", "sleep", str(seconds)])
		collapse = f"perf script -i {raw} | stackcollapse-perf.pl"
	subprocess.run(f"{collapse} | flamegraph.pl > {svg}", shell=True, check=True)


def nginx(workdir):
	# Same workers, files, and logging as our server, with nginx's own file cache and no keep-alive cap
	user = "user root;" if os.geteuid() == 0 else ""
	with open(os.path.join(workdir, "nginx.conf"), "w") as f:
		f.write(f"""
worker_processes 4;
{user}
pid {workdir}/nginx.pid;
error_log {workdir}/error.log;
events {{}}
http {{
	access_log off;
	open_file_cache max=1000;
	keepalive_requests 100000000;
	server {{
		listen 8080;
		root {workdir}/example/www;
	}}
}}
""")
	return ["nginx", "-p", workdir, "-c", "nginx.conf", "-g", "daemon off;"]


def servers(exe, workdir, args):
	flags = ["--no-tls", "--no-access-log", "--no-request-log"]
	if args.disk:
		flags.append("--no-preload")
	cmds = {
		"thread-per-connection": [exe, "--thread-per-connection", *flags],
		"event-loop": [exe, *flags],
	}
	if args.nginx:
		cmds["nginx"] = nginx(workdir)
	return {name: pinned(cmd, "0-3") for name, cmd in cmds.items()}


def measure(cmd, workdir, args, svg):
	server = subprocess.Popen(cmd, cwd=workdir, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
	try:
		time.sleep(0.5)
		if server.poll() is not None:
			sys.exit("Server exited on startup; is port 8080 in use?")
		subprocess.run(wrk(args, 1), stdout=subprocess.DEVNULL, check=True)  # Warm-up
		load = subprocess.Popen(wrk(args, args.duration), stdout=subprocess.PIPE, text=True)
		if svg:
			time.sleep(1)
			profile(server.pid, args.duration - 2, svg)
		return parse(load.communicate()[0])
	finally:
		server.terminate()
		server.wait()


def report(results):
	print(f"{'median':<22}{'req/s':>10}{'spread':>8}{'p50 ms':>9}{'p99 ms':>9}")
	for name, runs in results.items():
		rates, p50s, p99s = zip(*runs)
		rps = statistics.median(rates)
		spread = (max(rates) - min(rates)) / rps * 100
		p50, p99 = statistics.median(p50s), statistics.median(p99s)
		print(f"{name:<22}{rps:>10.0f}{spread:>7.0f}%{p50:>9.2f}{p99:>9.2f}")


def parse_args():
	parser = argparse.ArgumentParser()
	parser.add_argument("--docker", action="store_true", help="run in the Linux container (epoll)")
	parser.add_argument("--flame", action="store_true", help="one profiled run per model, writing flamegraphs")
	parser.add_argument("--nginx", action="store_true", help="also run nginx on the same files")
	parser.add_argument("--disk", action="store_true", help="read files from disk instead of memory")
	parser.add_argument("-c", "--conns", type=int, default=48, help="connections")
	parser.add_argument("-t", "--threads", type=int, default=4, help="wrk threads")
	parser.add_argument("-d", "--duration", type=int, default=10, help="seconds per run")
	parser.add_argument("-r", "--reps", type=int, default=3, help="runs per model; medians are reported")
	parser.add_argument("-p", "--path", default="/file1.txt", help="request path")
	return parser.parse_args()


def main():
	sys.stdout.reconfigure(line_buffering=True)
	args = parse_args()
	if args.docker:
		rest = [arg for arg in sys.argv[1:] if arg != "--docker"]
		run(["docker", "compose", "run", "--rm", "server", "./bench.py", *rest])
		return

	run(["cmake", "--preset", "bench"])
	run(["cmake", "--build", "--preset", "bench"])
	build = os.path.abspath(f"build/bench-{platform.system()}")
	exe = os.path.join(build, "ou_http_server")
	print(platform.system(), platform.machine(), " ".join(wrk(args, args.duration)))

	with tempfile.TemporaryDirectory(prefix="ou-bench-") as workdir:
		shutil.copytree("example/www", os.path.join(workdir, "example/www"))
		cmds = servers(exe, workdir, args)
		results = {name: [] for name in cmds}
		# Alternate models within each round so a slow stretch on the host hits all of them
		for _ in range(1 if args.flame else args.reps):
			for name, cmd in cmds.items():
				svg = None
				if args.flame and name != "nginx":
					svg = os.path.join(build, f"flame-{name}.svg")
				results[name].append(measure(cmd, workdir, args, svg))

	report(results)


if __name__ == "__main__":
	main()
