# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Independent integer fully-connected oracle for the fixed Sine asset."""
from pathlib import Path
import struct,math,json,hashlib
root = Path(__file__).resolve().parents[3]
b=(root/'models/tflite/sine/sine.tflite').read_bytes()
def u32(o):return struct.unpack_from('<I',b,o)[0]
def field(o,k):
 v=o-struct.unpack_from('<i',b,o)[0]; length=struct.unpack_from('<H',b,v)[0];p=v+4+2*k
 offset=struct.unpack_from('<H',b,p)[0] if p<v+length else 0
 return o+offset if offset else None
def follow(o):return o+u32(o)
def vector(o,k,width=4):
 p=field(o,k)
 if p is None:return []
 v=follow(p);return [v+4+width*i for i in range(u32(v))]
def scalar(o,k,fmt,default=0):
 p=field(o,k);return struct.unpack_from('<'+fmt,b,p)[0] if p else default
model=u32(0);graph=follow(vector(model,2)[0]);buffers=[follow(x) for x in vector(model,4)];tensors=[]
for loc in vector(graph,0):
 t=follow(loc);q=follow(field(t,4));dtype=scalar(t,1,'b');buffer=buffers[scalar(t,2,'I')]
 data=[b[x] for x in vector(buffer,0,1)]
 if dtype==9:data=[x if x<128 else x-256 for x in data]
 if dtype==2:data=list(struct.unpack('<'+'i'*(len(data)//4),bytes(data)))
 tensors.append({'shape':[struct.unpack_from('<i',b,x)[0] for x in vector(t,0)],'dtype':dtype,'data':data,'scales':[struct.unpack_from('<f',b,x)[0] for x in vector(q,2)],'zero':[struct.unpack_from('<q',b,x)[0] for x in vector(q,3,8)]})
def rounded_divide(x,shift):
 if shift==0:return x
 mask=(1<<shift)-1;remainder=x&mask;threshold=(mask>>1)+(x<0)
 return (x>>shift)+(remainder>threshold)
def high_mul(x,y):
 product=x*y;nudge=(1<<30) if product>=0 else 1-(1<<30)
 n=product+nudge
 return n//(1<<31) if n>=0 else -((-n)//(1<<31))
def requant(x,ratio):
 frac,shift=math.frexp(ratio);multiplier=int(math.floor(frac*(1<<31)+0.5))
 if multiplier==(1<<31):multiplier//=2;shift+=1
 return rounded_divide(high_mul(x*(1<<max(shift,0)),multiplier),max(-shift,0))
ops=[]
for loc in vector(graph,3):
 op=follow(loc);ins=[struct.unpack_from('<i',b,x)[0] for x in vector(op,1)];out=u32(vector(op,2)[0]);options=follow(field(op,4));activation=scalar(options,0,'b')
 ops.append((ins,out,activation))
def execute(x):
 data={0:[x]}
 for (i,w,bi),o,activation in ops:
  ti,tw,tb,to=[tensors[k] for k in (i,w,bi,o)]
  assert len(ti['scales'])==len(tw['scales'])==len(to['scales'])==1
  assert tw['zero']==[0] and activation in (0,1)
  nout,nin=tw['shape'];actual=[]
  for row in range(nout):
   acc=tb['data'][row]+sum((a-ti['zero'][0])*weight for a,weight in zip(data[i],tw['data'][row*nin:(row+1)*nin]))
   q=requant(acc,ti['scales'][0]*tw['scales'][0]/to['scales'][0])+to['zero'][0]
   actual.append(max(to['zero'][0] if activation==1 else -128,min(127,q)))
  data[o]=actual
 return data[9][0]
raw_inputs=[-128,-96,-64,-32,0,32,64,96,127]
values=[{'input':x,'output':execute(x),'x':(x-tensors[0]['zero'][0])*tensors[0]['scales'][0],'y':(execute(x)-tensors[9]['zero'][0])*tensors[9]['scales'][0]} for x in raw_inputs]
result={'sha256':hashlib.sha256(b).hexdigest(),'input':{k:v for k,v in tensors[0].items() if k!='data'},'output':{k:v for k,v in tensors[9].items() if k!='data'},'values':values}
print(json.dumps(result,indent=2))
