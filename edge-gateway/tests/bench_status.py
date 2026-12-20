#!/usr/bin/env python3
"""对网关状态服务做并发基准测试（每个请求新建 TCP 连接）。"""
import argparse
import http.client
import json
import statistics
import threading
import time


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--host', default='127.0.0.1')
    ap.add_argument('--port', type=int, default=18080)
    ap.add_argument('--clients', type=int, default=1)
    ap.add_argument('--duration', type=float, default=3.0)
    ap.add_argument('--timeout', type=float, default=5.0)
    args = ap.parse_args()

    stop = threading.Event()
    lock = threading.Lock()
    latencies = []
    ok = 0
    err = 0
    errors = []

    def worker():
        nonlocal ok, err
        local_ok = 0
        local_err = 0
        local_lat = []
        while not stop.is_set():
            t0 = time.perf_counter()
            try:
                conn = http.client.HTTPConnection(args.host, args.port, timeout=args.timeout)
                conn.request('GET', '/', headers={'Connection': 'close'})
                resp = conn.getresponse()
                body = resp.read()
                conn.close()
                if resp.status != 200 or not body.startswith(b'{'):
                    raise RuntimeError(f'bad response status={resp.status} len={len(body)}')
                local_ok += 1
                local_lat.append(time.perf_counter() - t0)
            except Exception as e:
                local_err += 1
                with lock:
                    errors.append(type(e).__name__ + ': ' + str(e)[:80])
        with lock:
            ok += local_ok
            err += local_err
            latencies.extend(local_lat)

    threads = [threading.Thread(target=worker) for _ in range(args.clients)]
    start = time.perf_counter()
    for t in threads:
        t.start()
    time.sleep(args.duration)
    stop.set()
    for t in threads:
        t.join()
    elapsed = time.perf_counter() - start

    lat = sorted(latencies)
    p95 = lat[int(len(lat) * 0.95) - 1] if lat else 0.0
    p99 = lat[int(len(lat) * 0.99) - 1] if lat else 0.0
    print(json.dumps({
        'clients': args.clients,
        'duration_s': round(elapsed, 2),
        'ok': ok,
        'errors': err,
        'qps': round(ok / elapsed, 1),
        'p50_ms': round((statistics.median(lat) if lat else 0) * 1000, 2),
        'p95_ms': round(p95 * 1000, 2),
        'p99_ms': round(p99 * 1000, 2),
        'sample_errors': errors[:5],
    }, ensure_ascii=False))


if __name__ == '__main__':
    main()
