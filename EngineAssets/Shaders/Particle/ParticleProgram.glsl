// Same bounded scalar program for Vulkan and capture/preview. Only the authoring
// compiler can emit instructions. Registers 0..9 are writable, 10..16 are inputs.
#ifdef __cplusplus
using glm::vec4;
using glm::min;
using glm::max;
using glm::clamp;
using glm::abs;
using glm::sin;
using glm::cos;
using glm::sqrt;
using glm::floor;
using std::isnan;
using std::isinf;
using uint=unsigned int;
void RunParticleProgram(const vec4* words, uint pc, uint endPC, float (&reg)[17],vec4 extras)
#else
layout(std430,set=0,binding=2) readonly buffer ParticleProgramData { vec4 words[]; };
void RunParticleProgram(uint pc, uint endPC, inout float reg[17],vec4 extras)
#endif
{
    float stack[16];
    int sp=0;
    float size0=reg[3],alpha0=reg[7],t=reg[15];
    while (pc<endPC)
    {
        vec4 ins=words[pc++];
        int op=int(ins.x), dst=int(ins.y);
        if (op==0) stack[sp++]=ins.z;
        else if (op==1) stack[sp++]=reg[dst];
        else if (op==2)
        {
            float v=stack[--sp];
            if (!isnan(v) && !isinf(v)) reg[dst]=clamp(v,-1.e9f,1.e9f);
        }
        else if (op<=6)
        {
            float b=stack[--sp], a=stack[sp-1];
            stack[sp-1]=op==3 ? a+b : op==4 ? a-b : op==5 ? a*b : (abs(b)<1.e-8f ? 0.f : a/b);
        }
        else if (op==7) stack[sp-1]=-stack[sp-1];
        else if (op==8) stack[sp-1]=sin(stack[sp-1]);
        else if (op==9) stack[sp-1]=cos(stack[sp-1]);
        else if (op==10) stack[sp-1]=abs(stack[sp-1]);
        else if (op==11) stack[sp-1]=sqrt(max(stack[sp-1],0.f));
        else if (op==12) stack[sp-1]=clamp(stack[sp-1],0.f,1.f);
        else if (op==13) stack[sp-1]-=floor(stack[sp-1]);
        else if (op==14 || op==15)
        {
            float b=stack[--sp];
            stack[sp-1]=op==14 ? min(stack[sp-1],b) : max(stack[sp-1],b);
        }
        else if (op==16)
        {
            sp-=2;
            stack[sp-1]=min(max(stack[sp-1],stack[sp]),stack[sp+1]);
        }
        else if (op==17) // Piecewise-linear size or gradient channel.
        {
            uint last=pc+uint(ins.z);
            vec4 a=words[pc++];
            float v=a.y;
            if (t>a.x)
            {
                while (pc<last)
                {
                    vec4 b=words[pc++];
                    if (t<=b.x)
                    {
                        v=b.x-a.x<1.e-6f ? a.y : a.y+(b.y-a.y)*((t-a.x)/(b.x-a.x));
                        break;
                    }
                    a=b;
                    v=b.y;
                }
            }
            pc=last;
            reg[dst]=dst==3 ? max(size0*v,0.f) : (ins.w>0.f ? alpha0*v : v);
        }
        else if (op==18)
        {
            float f=reg[13]*ins.z;
            reg[9]=ins.z>0.f ? f-floor(f/ins.y)*ins.y : min(ins.y-1.f,t*ins.y);
        }
        else if (op==19)
        {
            bool seconds=(dst&1)!=0, fadeOut=(dst&2)!=0;
            float age=seconds ? reg[13] : t;
            float duration=(dst&8)!=0 ? (fadeOut ? extras.z : extras.y) : ins.z;
            float start=fadeOut ? (seconds ? reg[14] : 1.f)-duration : ins.w;
            if (fadeOut ? age>start : age<start+duration)
            {
                float f=clamp((age-start)/duration,0.f,1.f);
                if ((dst&4)!=0) f=f*f*(3.f-2.f*f);
                reg[7]=alpha0*(fadeOut ? 1.f-f : f);
            }
        }
    }
    reg[3]=max(reg[3],0.f);
    reg[9]=max(reg[9],0.f);
}
