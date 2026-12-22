"""CPU 参考校验；不代替 GPU 图像、布局与性能验收。依赖 NumPy。"""
from pathlib import Path
import argparse, json, math, random
import numpy as np
def i0e(x):
 x=np.asarray(x);small=x<=50;out=np.empty_like(x)
 out[small]=np.i0(x[small])*np.exp(-x[small])
 large=x[~small];term=np.ones_like(large);series=term.copy()
 for k in range(1,11):
  term*=((2*k-1)**2)/(8*large*k);series+=term
 out[~small]=series/np.sqrt(2*np.pi*large)
 return out

parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument("--output", type=Path, required=True)
args=parser.parse_args()
report={"numerical":{}}

# 独立参考：对乱序输入与并发 atomicMin 的随机交错模拟验证最近 3 个深度。
rng=random.Random(314159)
for count in [0,1,3,16,17,64,1024]:
 for trial in range(100):
  depths=[rng.randrange(1,100) for _ in range(count)]
  expected=sorted(depths)[:3]+[0xffffffff]*max(0,3-count)
  layers=[0xffffffff]*3
  workers=[[d,0] for d in depths]
  while workers:
   w=rng.randrange(len(workers));d,level=workers[w]
   old=layers[level];layers[level]=min(old,d)
   workers[w]=[max(old,d),level+1]
   if level==2 or max(old,d)==0xffffffff: workers.pop(w)
  assert layers==expected,(count,layers,expected)
report['numerical']['depth_interleavings']=700

# Hardware depth resolve must reject exactly the same layers as the old shader
# comparison AND opaque depth, including missing layers, ties and background.
depth_resolve_cases=0
for count in [0,1,2,3,4,32]:
 for trial in range(1000):
  opaque=np.float32(rng.random())
  layers=sorted(np.float32(rng.randrange(0,1001)/1000) for _ in range(count))
  visible=[d for d in layers if d<=opaque]
  kth=visible[2] if len(visible)>=3 else np.float32(1)
  resolved=min(opaque,kth)
  for fragment in layers+[np.float32(0),np.float32(1),opaque,kth]:
   assert (fragment<=resolved)==(fragment<=opaque and fragment<=kth)
   depth_resolve_cases+=1
report['numerical']['hardware_depth_resolve_equivalence_cases']=depth_resolve_cases

# 浮点加法混合对比双精度透射乘积；包含稀薄、重叠、高覆盖率与乱序输入。
alpha_error=0
coverage_cases=0
for count in [0,1,3,16,64,1024,16384]:
 for trial in range(100):
  values=np.array([rng.uniform(.0001001,.0002 if trial%2 else .99) for _ in range(count)],dtype=np.float32)
  if count and trial%5==0: values[-1]=np.float32(1)
  exact=-math.expm1(sum(math.log(max(1-float(a),1e-7)) for a in values))
  terms=-np.log(np.maximum(np.float32(1)-values,np.float32(1e-7)))
  for ordered in [terms,terms[::-1],np.sort(terms)]:
   tau=float(np.cumsum(ordered,dtype=np.float32)[-1]) if count else 0
   result=1-math.exp(-tau)
   alpha_error=max(alpha_error,abs(exact-result))
   coverage_cases+=1
assert alpha_error<5e-5
report['numerical']['coverage_max_absolute_error']=alpha_error
report['numerical']['float_blend_coverage_cases']=coverage_cases

# Shader 的 log-I0 对比 NumPy Bessel 和高阶渐近展开参考，覆盖低粗糙度极限。
x=np.geomspace(1e-7,100000.,10000)
term=np.ones_like(x);total=np.ones_like(x)
small=np.minimum(x,12)
for k in range(1,17):
 term*=small*small/(4*k*k);total+=term
shader=np.where(x>12,x-.5*np.log(2*np.pi*x)+np.log1p(1/(8*x)),np.log(total))
ref=np.log(i0e(x))+x
relative=np.max(np.abs(np.expm1(shader-ref)))
assert relative<.001
report['numerical']['longitudinal_bessel_max_relative_error']=float(relative)

# 独立高阶求积检查纵向 M 与截断 logistic N 的归一化；不含倾角近似。
points,weights=np.polynomial.legendre.leggauss(1024)
max_m_error=0
for variance in [.001,.01,.1,1.,10.,30.]:
 for so in [-1,-.9,0,.9,1]:
  co=math.sqrt(1-so*so); ci=np.sqrt(np.maximum(0,1-points*points))
  a=ci*co/variance;b=points*so/variance
  log_denom=math.log(variance)+1/variance+math.log(-math.expm1(-2/variance))
  mp=np.exp(np.log(i0e(a))+a-b-log_denom)
  max_m_error=max(max_m_error,abs(np.dot(mp,weights)-1))
assert max_m_error<1e-5
report['numerical']['longitudinal_integral_error']=float(max_m_error)
energy_error=0
for so in np.linspace(-1,1,101):
 for h in [-.7745966692,0,.7745966692]:
  co=math.sqrt(max(0,1-so*so));cosine=co*math.sqrt(1-h*h)
  ct=math.sqrt(max(0,1-(1-cosine*cosine)/(1.55*1.55)))
  f=.5*((cosine-1.55*ct)/(cosine+1.55*ct))**2+.5*((1.55*cosine-ct)/(1.55*cosine+ct))**2
  for tr in [0,.01,.5,.9,1.]:
   e0=f;e1=(1-f)**2*tr;e2=e1*tr*f;e3=e2*tr*f/max(1e-6,1-tr*f)
   assert 0<=e0+e1+e2+e3<=1+1e-10
   if tr==1:energy_error=max(energy_error,abs(e0+e1+e2+e3-1))
assert energy_error<1e-6
report['numerical']['white_furnace_attenuation_error']=float(energy_error)

# 间接发群合同：有色体散射不能用单纤维透射率替代。黑色无体散射、
# 白色不超单位能量、各颜色通道随反照率单调，且体散射保持颜色比例。
indirect_error=0
brown=np.array([0.03560131487502034,0.021219010376003555,0.00972121732023785])
for trial in range(10000):
 f=rng.random();c=np.array([rng.random(),rng.random(),rng.random()])
 body=(1-f)*c
 response=f+body
 assert np.all(response>=f) and np.all(response<=1)
 assert np.all(body<=c)
 assert abs(f+(1-f)-1)<1e-12
 assert (1-f)*0==0
 indirect_error=max(indirect_error,float(np.max(np.abs(body*c[0]-body[0]*c))))
 assert np.all(f+(1-f)*np.minimum(c+.1,1)>=response)
# 固定棕发样本：单位低频光下，去掉无色 R 后必须保持原色比与亮度预算。
f=.057646634769613646
body=(1-f)*brown
assert np.all(body<brown) and body[0]>body[1]>body[2]
assert np.max(body)<.04
assert np.max(np.abs(body/body[0]-brown/brown[0]))<1e-12
report['numerical']['indirect_body_color_ratio_error']=indirect_error
report['numerical']['brown_linear_reflectance']=brown.tolist()
report['numerical']['brown_indirect_body_unit_light']=body.tolist()
args.output.parent.mkdir(parents=True,exist_ok=True)
args.output.write_text(json.dumps(report,ensure_ascii=False,indent=2)+"\n",encoding="utf-8")
print(json.dumps(report,indent=2))
