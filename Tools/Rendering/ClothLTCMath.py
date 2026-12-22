"""Pure numerical representation of LTC distributions for offline tools.

A lower-triangular covariance factor with logarithmic positive diagonal and
one unit axis removes the irrelevant cosine-frame Z rotation. Interpolating
this representation preserves invertibility; interpolating arbitrary M does not.
The nine coefficients are [log C00, C10, log C11, C20, C21, log C22, ux, uy, uz].
"""
import itertools
import numpy as np


def reflection_frame(nov, phi):
    """在镜面反射方向的随动坐标中插值，避免窄峰随视角移动时被展宽。"""
    c,s = np.cos(phi),np.sin(phi)
    radial = np.sqrt(max(1-nov*nov,0))
    return np.array([[nov*c,-s,-radial*c],[nov*s,c,-radial*s],[radial,0,nov]])


def encode_frames(matrices):
    matrices = np.asarray(matrices,dtype=float)
    matrices = matrices/np.linalg.norm(matrices,axis=(-2,-1),keepdims=True)
    factor = np.linalg.cholesky(matrices@np.swapaxes(matrices,-1,-2))
    axis = np.linalg.solve(factor,matrices[..., :, 2:3])[...,0]
    axis /= np.linalg.norm(axis,axis=-1,keepdims=True)
    return np.stack([np.log(factor[...,0,0]),factor[...,1,0],np.log(factor[...,1,1]),
                     factor[...,2,0],factor[...,2,1],np.log(factor[...,2,2]),
                     axis[...,0],axis[...,1],axis[...,2]],axis=-1)


def decode_frames(frames):
    frames = np.asarray(frames,dtype=float)
    factor = np.zeros(frames.shape[:-1]+(3,3))
    factor[...,0,0]=np.exp(frames[...,0]);factor[...,1,0]=frames[...,1]
    factor[...,1,1]=np.exp(frames[...,2]);factor[...,2,0]=frames[...,3]
    factor[...,2,1]=frames[...,4];factor[...,2,2]=np.exp(frames[...,5])
    axis=frames[...,6:9]
    length=np.linalg.norm(axis,axis=-1,keepdims=True)
    if np.any(length<1e-8): raise ValueError('LTC interpolation cancelled the support axis')
    axis=axis/length
    helper=np.where((np.abs(axis[...,2])<.999)[...,None],np.array([0,0,1]),np.array([0,1,0]))
    tangent=np.cross(axis,helper);tangent/=np.linalg.norm(tangent,axis=-1,keepdims=True)
    rotation=np.stack([tangent,np.cross(axis,tangent),axis],axis=-1)
    return factor@rotation


def decode_inverse_frame(frame, orientation, dtype=np.float64):
    """用三角回代构造逆矩阵，避免窄各向异性分布的通用逆矩阵消减。"""
    f=np.asarray(frame,dtype=dtype)
    d=np.exp(f[[0,2,5]])
    C=np.array([[d[0],0,0],[f[1],d[1],0],[f[3],f[4],d[2]]],dtype=dtype)
    inv=np.array([[1/d[0],0,0],[-f[1]/d[0]/d[1],1/d[1],0],
        [(f[1]*f[4]/d[1]-f[3])/d[0]/d[2],-f[4]/d[1]/d[2],1/d[2]]],dtype=dtype)
    u=f[6:9]/np.linalg.norm(f[6:9])
    helper=np.array([0,0,1] if abs(u[2])<.999 else [0,1,0],dtype=dtype)
    t=np.cross(u,helper);t/=np.linalg.norm(t)
    R=np.stack([t,np.cross(u,t),u],axis=-1)
    orientation=np.asarray(orientation,dtype=dtype)
    M=orientation@C@R
    return R.T@inv@orientation.T, dtype(.5)*(dtype(1)+M[2,2]/np.linalg.norm(M[2]))


def clip_horizon(vertices):
    result = []
    for previous, current in zip(np.roll(vertices, 1, axis=0), vertices):
        old_in, new_in = previous[2] >= 0, current[2] >= 0
        if old_in != new_in:
            t = previous[2] / (previous[2] - current[2])
            result.append(previous + t * (current - previous))
        if new_in:
            result.append(current)
    return np.asarray(result)


def integrate(vertices, matrix):
    hemisphere_mass = .5 * (1 + matrix[2,2]/np.linalg.norm(matrix[2]))
    return integrate_inverse(vertices,np.linalg.inv(matrix),hemisphere_mass)


def integrate_inverse(vertices, inverse_matrix, hemisphere_mass):
    vertices = clip_horizon(vertices)
    if len(vertices) < 3:
        return 0.
    vertices = clip_horizon(vertices @ inverse_matrix.T)
    if len(vertices) < 3:
        return 0.
    vertices = vertices/np.maximum(np.linalg.norm(vertices,axis=1,keepdims=True),1e-20)
    integral = vertices.dtype.type(0)
    for a, b in zip(vertices, np.roll(vertices, -1, axis=0)):
        cross = np.cross(a, b)
        sine = np.linalg.norm(cross)
        integral += cross[2] * np.arctan2(sine, np.clip(np.dot(a, b), -1, 1)) / max(sine, 1e-20)
    return abs(integral) / (2 * np.pi * max(hemisphere_mass, 1e-6))


def cosine_moments(vertices, degree=6):
    """球面多边形的积分 I[k]=integral(z**k dOmega)，由边界递推计算。

    先裁剪到物理正半球。Laplace-Beltrami 分部积分把各阶矩化为
    大圆边上的正弦幂积分；不把平面面积采样误作立体角采样。
    """
    vertices = clip_horizon(vertices)
    dtype=np.result_type(vertices.dtype,np.float32)
    moments = np.zeros(degree+1,dtype=dtype)
    if len(vertices)<3: return moments
    vertices = vertices/np.linalg.norm(vertices,axis=1,keepdims=True)
    boundary = np.zeros(degree,dtype=dtype)
    for a,b in zip(vertices,np.roll(vertices,-1,axis=0)):
        cross = np.cross(a,b);sine = np.linalg.norm(cross);cosine = np.dot(a,b)
        if sine<1e-14: continue
        nz = cross[2]/sine
        edge = np.zeros(degree,dtype=dtype)
        edge[0]=np.arctan2(sine,cosine)
        start=(b[2]-cosine*a[2])/sine;end=(cosine*b[2]-a[2])/sine
        if degree>1: edge[1]=start-end
        for k in range(2,degree):
            edge[k]=(k-1)/k*(1-nz*nz)*edge[k-2]-(b[2]**(k-1)*end-a[2]**(k-1)*start)/k
        boundary+=nz*edge
    for i in range(1,len(vertices)-1):
        a,b,c=vertices[[0,i,i+1]]
        moments[0]+=2*np.arctan2(np.dot(a,np.cross(b,c)),1+np.dot(a,b)+np.dot(b,c)+np.dot(c,a))
    for k in range(1,degree+1):
        moments[k]=boundary[k-1]/(k+1)
        if k>1: moments[k]+=(k-1)/(k+1)*moments[k-2]
    return moments if moments[1]>=0 else -moments


def interpolate_author_table(lut, V, ax, ay, inverse_interpolation=False):
    if ax > 1 or ay > 1:
        return None
    # Author table dimensions are alpha, lambda, theta, phi. Axes satisfy ax>=ay.
    theta = np.arccos(np.clip(V[2], 0, 1))
    phi = np.arctan2(abs(V[1]), abs(V[0]))
    # The author's fitter places the final theta at 0.9999 * pi/2.
    coordinate = np.clip(np.array([ax, ay / ax, theta * 2 / (np.pi * .9999), phi * 2 / np.pi]), 0, 1) * 7
    low = np.floor(coordinate).astype(int)
    high = np.minimum(low + 1, 7)
    blend = coordinate - low
    matrix = np.zeros((3, 3))
    for corner in itertools.product([0, 1], repeat=4):
        indices = tuple(high[i] if c else low[i] for i, c in enumerate(corner))
        weight = np.prod([blend[i] if c else 1 - blend[i] for i, c in enumerate(corner)])
        corner_matrix = lut[indices]
        matrix += (np.linalg.inv(corner_matrix) if inverse_interpolation else corner_matrix) * weight
    if inverse_interpolation:
        matrix = np.linalg.inv(matrix)
    return np.diag([1 if V[0] >= 0 else -1, 1 if V[1] >= 0 else -1, 1]) @ matrix

