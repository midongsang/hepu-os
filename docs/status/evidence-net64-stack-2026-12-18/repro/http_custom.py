import http.server, socketserver
class H(http.server.BaseHTTPRequestHandler):
    protocol_version='HTTP/1.1'
    def log_message(self,*a): pass
    def do_GET(self):
        if self.path=='/redirect':
            b=b'go'; self.send_response(302); self.send_header('Location','/final'); self.send_header('Content-Length','2'); self.end_headers(); self.wfile.write(b)
        elif self.path=='/chunk':
            self.send_response(200); self.send_header('Transfer-Encoding','chunked'); self.end_headers()
            for part in [b'Hello',b'Chunked-',b'HTTP11!']:
                self.wfile.write(('%x\r\n'%len(part)).encode()+part+b'\r\n')
            self.wfile.write(b'0\r\n\r\n')
        elif self.path=='/final':
            b=b'REDIRECT_OK_HTTP11'; self.send_response(200); self.send_header('Content-Length',str(len(b))); self.end_headers(); self.wfile.write(b)
        else:
            b=b'HELLO_WORLD'; self.send_response(200); self.send_header('Content-Length',str(len(b))); self.end_headers(); self.wfile.write(b)
    def do_HEAD(self):
        self.send_response(200)
        self.send_header('Content-Length','11')
        self.end_headers()

    def do_POST(self):
        n=int(self.headers.get('Content-Length','0')); data=self.rfile.read(n)
        b=b'POST_ECHO:'+data; self.send_response(200); self.send_header('Content-Length',str(len(b))); self.end_headers(); self.wfile.write(b)
socketserver.TCPServer.allow_reuse_address=True
with socketserver.TCPServer(('127.0.0.1',8099),H) as s: s.serve_forever()
