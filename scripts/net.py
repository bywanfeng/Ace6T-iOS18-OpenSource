import socket,ssl,ipaddress,subprocess,sys
import dns.message, dns.rdatatype
def direct(kind):
 s=socket.socket(socket.AF_INET,kind)
 index=socket.if_nametoindex("en0")
 s.setsockopt(socket.IPPROTO_IP,25,index)
 if s.getsockopt(socket.IPPROTO_IP,25)!=index: raise OSError('not bound to en0')
 ip=subprocess.check_output(['/usr/sbin/ipconfig','getifaddr','en0'],text=True).strip()
 s.bind((ip,0)); s.settimeout(15)
 return s
def resolve(host):
 for ns in ['223.5.5.5','119.29.29.29','1.1.1.1']:
  try:
   with direct(socket.SOCK_DGRAM) as s:
    s.settimeout(3);s.connect((ns,53))
    q=dns.message.make_query(host,'A');s.send(q.to_wire());a=dns.message.from_wire(s.recv(8192))
    if not q.is_response(a):continue
    ips=[x.address for rr in a.answer if rr.rdtype==dns.rdatatype.A for x in rr if ipaddress.ip_address(x.address).is_global]
    if ips: return ips
  except OSError as ex:print(ns,ex,file=sys.stderr)
 raise OSError('no physical DNS')
if __name__=='__main__':
 for name in sys.argv[1:]:
  ips=resolve(name); print(name,ips,flush=True)
  with direct(socket.SOCK_STREAM) as s:
   s.connect((ips[0],443))
   with ssl.create_default_context().wrap_socket(s,server_hostname=name) as ss:
    print(ss.getsockname(),ss.getpeername(),ss.getsockopt(socket.IPPROTO_IP,25),ss.getpeercert()['issuer'])
import http.client,urllib.parse
class Physical(http.client.HTTPSConnection):
 def __init__(self,host,ip):
  super().__init__(host,context=ssl.create_default_context(cafile='/etc/ssl/cert.pem'),timeout=40)
  self.ip=ip
 def connect(self):
  if not ipaddress.ip_address(self.ip).is_global:raise ValueError("not public")
  s=direct(socket.SOCK_STREAM)
  s.connect((self.ip,443))
  self.sock=self._context.wrap_socket(s,server_hostname=self.host)
  self.sock.settimeout(40)
  idx=self.sock.getsockopt(socket.IPPROTO_IP,25)
  if idx!=socket.if_nametoindex('en0'): self.close();raise OSError('unexpected interface')
  print('bound en0',idx,self.sock.getsockname(),self.host,self.sock.getpeername(),'TLS',self.sock.version(),flush=True)
def request(url,ips,start,end,i=0):
 u=urllib.parse.urlsplit(url)
 if u.scheme!='https' or u.port not in (None,443) or u.username: raise ValueError(url)
 c=Physical(u.hostname,ips[i%len(ips)])
 c.request('GET',u.path+('?' + u.query if u.query else ''),headers={'Range':f'bytes={start}-{end}','User-Agent':'Mozilla/5.0','Accept-Encoding':'identity'})
 r=c.getresponse()
 if r.status!=206 or r.getheader('Content-Range','').split('/')[0]!=f'bytes {start}-{end}':
  print(r.status, r.getheaders()[:15]); c.close();raise OSError('invalid range')
 return c,r
