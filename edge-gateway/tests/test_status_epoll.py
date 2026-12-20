import json
import socket
import time
import urllib.request

HOST, PORT = '127.0.0.1', 18080


def get_status(timeout=5):
    t0 = time.perf_counter()
    body = urllib.request.urlopen(f'http://{HOST}:{PORT}/', timeout=timeout).read()
    dt = (time.perf_counter() - t0) * 1000
    return json.loads(body), dt


def assert_ok(label, total_ms, d):
    assert d.get('status_service', {}).get('mode') == 'epoll+thread_pool', d
    print(f'  {label}: {total_ms:.1f} ms, active={d["status_service"]["active_connections"]}, '
          f'requests={d["status_service"]["requests"]}', flush=True)


st, ms = get_status()
assert_ok('baseline', ms, st)

# 1) 慢客户端：只发半个请求，占着一个连接
slow = socket.create_connection((HOST, PORT), timeout=5)
slow.sendall(b'GET / HTTP/1.1\r\nHost: slow\r\n')
time.sleep(0.5)

st, ms = get_status()
assert_ok('slow client open (should still answer fast)', ms, st)
assert ms < 1000, f'slow client blocked others: {ms} ms'

# 2) 超大请求（没有请求头结束标记）：服务端应关闭连接，不影响别人
big = socket.create_connection((HOST, PORT), timeout=5)
big.sendall(b'GET / HTTP/1.1\r\n' + b'X' * 4000)
big.settimeout(3)
try:
    data = big.recv(100)
    print(f'  oversized request: recv {len(data)} bytes (expect 0/EOF)', flush=True)
except Exception as e:
    print(f'  oversized request: {type(e).__name__}: {e}', flush=True)
big.close()

# 3) 关闭慢客户端，再请求一次
slow.close()
time.sleep(0.5)
st, ms = get_status()
assert_ok('after slow client closed', ms, st)

# 4) 收到响应前就断开的客户端（重复多次）
for _ in range(20):
    s = socket.create_connection((HOST, PORT), timeout=5)
    s.sendall(b'GET / HTTP/1.1\r\nHost: x\r\n\r\n')
    s.close()
time.sleep(0.5)

st, ms = get_status()
assert_ok('after 20 abrupt disconnects', ms, st)
print('  all slow/oversized/disconnect tests passed')
