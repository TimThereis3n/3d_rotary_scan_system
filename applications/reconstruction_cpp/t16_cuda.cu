#include "t16_cuda.h"
#include <cuda_runtime.h>
#include <math_constants.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>

namespace t16 {
namespace {
constexpr double pi=3.14159265358979323846,cycle=32*pi;
void check(cudaError_t status,const char* operation) {
    if(status!=cudaSuccess) throw std::runtime_error(std::string(operation)+": "+cudaGetErrorString(status));
}
struct Buffer {
    void* data=nullptr;std::size_t capacity=0;
    ~Buffer(){if(data)cudaFree(data);}
    void reserve(std::size_t bytes) {
        if(bytes<=capacity)return;
        void* next=nullptr;check(cudaMalloc(&next,bytes),"T16 CUDA allocation");
        if(data)cudaFree(data);data=next;capacity=bytes;
    }
    template<class T> T* get(){return static_cast<T*>(data);}
    template<class T> void upload(const std::vector<T>& values) {
        reserve(values.size()*sizeof(T));
        check(cudaMemcpy(data,values.data(),values.size()*sizeof(T),cudaMemcpyHostToDevice),"T16 CUDA model upload");
    }
};
__device__ double modulo(double a,double b){return a-b*floor(a/b);}
__global__ void decodePixels(const std::uint8_t* images,std::size_t pixels,std::size_t first,std::size_t end,
                             PhaseParameters p,const double* lookup,float* wrappedOut,float* candidateOut,
                             float* phaseOut,std::uint8_t* optical) {
    const std::size_t i=first+static_cast<std::size_t>(blockIdx.x)*blockDim.x+threadIdx.x;
    if(i>=end)return;
    constexpr std::size_t pairs=511u*511u;
    const double i1=images[i],i2=images[pixels+i],i3=images[2*pixels+i],i4=images[3*pixels+i];
    const auto pair=static_cast<std::size_t>(int(i4-i2)+255)*511u+static_cast<std::size_t>(int(i1-i3)+255);
    const double wrapped=lookup[pair],amplitude=lookup[pairs+pair];
    const double black=images[4*pixels+i],white=images[5*pixels+i],contrast=white-black;
    const double closure=fabs(i1+i3-i2-i4)/fmax(4*amplitude,1.);
    const bool quality=i1<p.saturation && i2<p.saturation && i3<p.saturation && i4<p.saturation &&
        contrast>=p.minContrast && black<p.saturation && white<p.saturation &&
        (!p.opticalQuality || (2*amplitude/fmax(contrast,1.)>=p.minNormalized && closure<=p.maxClosure));
    int word=0,weakMask=0,weakCount=0,prefix=0,idx=0;bool unsaturated=true;
    for(int bit=0;bit<5;++bit) {
        const int a=images[(6+2*bit)*pixels+i],b=images[(7+2*bit)*pixels+i];
        const bool weak=.5*abs(a-b)<=p.grayConfidence*fmax(contrast,0.);
        word=2*word+(a>b);weakMask|=int(weak)<<(4-bit);weakCount+=weak;
        unsaturated=unsaturated && a<p.saturation && b<p.saturation;
        prefix^=a>b;idx=2*idx+prefix;
    }
    wrappedOut[i]=static_cast<float>(wrapped);candidateOut[i]=nanf("");phaseOut[i]=nanf("");optical[i]=0;
    if(quality && unsaturated && amplitude>=4 && amplitude>0)candidateOut[i]=static_cast<float>(wrapped);
    int other=0;prefix=0;
    for(int bit=4;bit>=0;--bit){prefix^=((word^weakMask)>>bit)&1;other=2*other+prefix;}
    const double q=(idx+.5)/2-wrapped/(2*pi),qo=(other+.5)/2-wrapped/(2*pi);
    const double k=round(q),ko=round(qo);
    const bool stable=modulo(k-ko,16)==0 && .5-fabs(q-k)>.05/(2*pi) && .5-fabs(qo-ko)>.05/(2*pi);
    if(quality && unsaturated && amplitude>=p.minModulation && amplitude>0 && (weakCount==0 || (weakCount==1 && stable))) {
        phaseOut[i]=static_cast<float>(modulo(wrapped+2*pi*k,cycle));optical[i]=255;
    }
}
struct DeviceModel {
    int width,height,terms,planes,radialTerms;
    double reference,inverseScale,bounds[2],roi[4],intrinsics[5],radial[3],tangent[2];
    const double *coefficients,*xPowers,*yPowers,*normals,*distances;
    const int* depthPowers;
};
__global__ void continuousPixels(const float* phase,const float* prior,float* depth,
                                 std::size_t first,std::size_t end,DeviceModel m) {
    const std::size_t i=first+static_cast<std::size_t>(blockIdx.x)*blockDim.x+threadIdx.x;
    if(i>=end)return;
    depth[i]=nanf("");if(!isfinite(phase[i]))return;
    const int row=static_cast<int>(i/m.width),col=static_cast<int>(i%m.width);
    double p[3]={0,0,0};
    for(int j=0;j<m.terms;++j)
        p[m.depthPowers[j]]+=m.coefficients[j]*m.xPowers[j*m.width+col]*m.yPowers[j*m.height+row];
    const bool extra=!isfinite(prior[i]);double zref=prior[i],lo=0,hi=0;
    if(extra) {
        const double yd=(row+1-m.intrinsics[3])/m.intrinsics[1];
        const double xd=(col+1-m.intrinsics[2]-m.intrinsics[4]*yd)/m.intrinsics[0];
        double x=xd,y=yd;
        for(int j=0;j<8;++j) {
            const double r2=x*x+y*y;
            double factor=1+m.radial[0]*r2+m.radial[1]*r2*r2;
            if(m.radialTerms>2)factor+=m.radial[2]*r2*r2*r2;
            const double dx=2*m.tangent[0]*x*y+m.tangent[1]*(r2+2*x*x);
            const double dy=m.tangent[0]*(r2+2*y*y)+2*m.tangent[1]*x*y;
            x=(xd-dx)/factor;y=(yd-dy)/factor;
        }
        lo=CUDART_INF;hi=-lo;
        for(int j=0;j<m.planes;++j) {
            const double z=m.distances[j]/(m.normals[3*j]*x+m.normals[3*j+1]*y+m.normals[3*j+2]);
            lo=fmin(lo,z);hi=fmax(hi,z);
        }
        zref=(lo+hi)/2;
    }
    double q=(1/zref-1/m.reference)/m.inverseScale;
    const double predicted=p[0]+p[1]*q+p[2]*q*q;
    double lifted=phase[i]+cycle*round((predicted-phase[i])/cycle);
    if(extra) {
        const double ql=(1/lo-1/m.reference)/m.inverseScale,qh=(1/hi-1/m.reference)/m.inverseScale;
        const double pl=p[0]+p[1]*ql+p[2]*ql*ql,ph=p[0]+p[1]*qh+p[2]*qh*qh;
        const double lower=ceil((fmin(pl,ph)-phase[i])/cycle),upper=floor((fmax(pl,ph)-phase[i])/cycle);
        if(lower!=upper || col+1<m.roi[0] || col+1>m.roi[2] || row+1<m.roi[1] || row+1>m.roi[3] ||
           (p[1]+2*p[2]*ql)*(p[1]+2*p[2]*qh)<=0)return;
        lifted=phase[i]+cycle*lower;
    }
    for(int j=0;j<6;++j) {
        const double derivative=p[1]+2*p[2]*q;
        if(!isfinite(derivative) || fabs(derivative)<=1e-8)return;
        q-=(p[0]+p[1]*q+p[2]*q*q-lifted)/derivative;
    }
    const double z=1/(1/m.reference+m.inverseScale*q),residual=fabs(p[0]+p[1]*q+p[2]*q*q-lifted);
    if(!isfinite(z) || z<m.bounds[0] || z>m.bounds[1] || residual>=1e-6 || (extra && (z<lo || z>hi)))return;
    depth[i]=static_cast<float>(z);
}
} // namespace

struct CudaReconstruction::Impl {
    int width,height;std::size_t pixels;
    Buffer images,lookup,wrapped,candidate,phase,optical,prior,depth;
    Buffer coefficients,xPowers,yPowers,normals,distances,depthPowers;
    std::vector<std::uint8_t> packed;
    DeviceModel model{};bool configured=false;
    Impl(int w,int h):width(w),height(h),pixels(static_cast<std::size_t>(w)*h) {
        if(w<=0 || h<=0)throw std::runtime_error("Invalid T16 CUDA image dimensions");
        constexpr std::size_t pairs=511u*511u;
        std::vector<double> table(2*pairs);
        for(int y=-255;y<=255;++y)for(int x=-255;x<=255;++x) {
            const auto i=static_cast<std::size_t>(y+255)*511u+static_cast<std::size_t>(x+255);
            const double a=std::atan2(double(y),double(x));
            table[i]=a-2*pi*std::floor(a/(2*pi));table[pairs+i]=.5*std::hypot(double(y),double(x));
        }
        lookup.upload(table);packed.resize(16*pixels);images.reserve(packed.size());
        for(auto* b:{&wrapped,&candidate,&phase,&prior,&depth})b->reserve(pixels*sizeof(float));
        optical.reserve(pixels);
    }
    template<class Launch> void run(Launch launch,const std::function<void()>& cancelled) {
        const std::size_t block=static_cast<std::size_t>(width)*64;
        for(std::size_t first=0;first<pixels;first+=block) {
            cancelled();const auto end=std::min(pixels,first+block);
            launch(first,end);check(cudaGetLastError(),"T16 CUDA kernel launch");
            check(cudaDeviceSynchronize(),"T16 CUDA kernel execution");
        }
        cancelled();
    }
};
CudaReconstruction::CudaReconstruction(int width,int height):impl_(std::make_unique<Impl>(width,height)){}
CudaReconstruction::~CudaReconstruction()=default;
void CudaReconstruction::decode(const std::array<const std::uint8_t*,16>& input,const PhaseParameters& parameters,
                                float* wrapped,float* candidate,float* phase,std::uint8_t* optical,
                                const std::function<void()>& cancelled) {
    auto& d=*impl_;cancelled();
    for(std::size_t j=0;j<input.size();++j){cancelled();std::copy_n(input[j],d.pixels,d.packed.data()+j*d.pixels);}
    check(cudaMemcpy(d.images.data,d.packed.data(),d.packed.size(),cudaMemcpyHostToDevice),"T16 CUDA image upload");
    d.run([&](std::size_t first,std::size_t end) {
        decodePixels<<<static_cast<unsigned>((end-first+255)/256),256>>>(d.images.get<std::uint8_t>(),d.pixels,first,end,parameters,
            d.lookup.get<double>(),d.wrapped.get<float>(),d.candidate.get<float>(),d.phase.get<float>(),d.optical.get<std::uint8_t>());
    },cancelled);
    const std::array<std::pair<float*,Buffer*>,3> outputs{{{wrapped,&d.wrapped},{candidate,&d.candidate},{phase,&d.phase}}};
    for(const auto& pair:outputs) {
        cancelled();check(cudaMemcpy(pair.first,pair.second->data,d.pixels*sizeof(float),cudaMemcpyDeviceToHost),"T16 CUDA phase download");
    }
    check(cudaMemcpy(optical,d.optical.data,d.pixels,cudaMemcpyDeviceToHost),"T16 CUDA evidence download");cancelled();
}
void CudaReconstruction::setModel(const ContinuousModel& input) {
    auto& d=*impl_;auto& m=d.model;
    if(input.width!=d.width || input.height!=d.height || input.terms<=0 || input.planes<=0 ||
       input.coefficients.size()!=static_cast<std::size_t>(input.terms) || input.depthPowers.size()!=input.coefficients.size() ||
       input.xPowers.size()!=input.coefficients.size()*d.width || input.yPowers.size()!=input.coefficients.size()*d.height ||
       input.normals.size()!=static_cast<std::size_t>(3*input.planes) || input.distances.size()!=static_cast<std::size_t>(input.planes) ||
       std::any_of(input.depthPowers.begin(),input.depthPowers.end(),[](int n){return n<0 || n>2;}))
        throw std::runtime_error("Invalid T16 CUDA continuous model");
    m.width=d.width;m.height=d.height;m.terms=input.terms;m.planes=input.planes;m.radialTerms=input.radialTerms;
    m.reference=input.reference;m.inverseScale=input.inverseScale;
    std::copy(input.bounds.begin(),input.bounds.end(),m.bounds);std::copy(input.roi.begin(),input.roi.end(),m.roi);
    std::copy(input.intrinsics.begin(),input.intrinsics.end(),m.intrinsics);
    std::copy(input.radial.begin(),input.radial.end(),m.radial);std::copy(input.tangent.begin(),input.tangent.end(),m.tangent);
    d.coefficients.upload(input.coefficients);m.coefficients=d.coefficients.get<double>();
    d.xPowers.upload(input.xPowers);m.xPowers=d.xPowers.get<double>();d.yPowers.upload(input.yPowers);m.yPowers=d.yPowers.get<double>();
    d.normals.upload(input.normals);m.normals=d.normals.get<double>();d.distances.upload(input.distances);m.distances=d.distances.get<double>();
    d.depthPowers.upload(input.depthPowers);m.depthPowers=d.depthPowers.get<int>();d.configured=true;
}
void CudaReconstruction::continuous(const float* phase,const float* prior,float* depth,const std::function<void()>& cancelled) {
    auto& d=*impl_;if(!d.configured)throw std::runtime_error("T16 CUDA model was not configured");
    cancelled();check(cudaMemcpy(d.phase.data,phase,d.pixels*sizeof(float),cudaMemcpyHostToDevice),"T16 CUDA phase upload");
    cancelled();check(cudaMemcpy(d.prior.data,prior,d.pixels*sizeof(float),cudaMemcpyHostToDevice),"T16 CUDA prior upload");
    d.run([&](std::size_t first,std::size_t end) {
        continuousPixels<<<static_cast<unsigned>((end-first+255)/256),256>>>(d.phase.get<float>(),d.prior.get<float>(),d.depth.get<float>(),first,end,d.model);
    },cancelled);
    check(cudaMemcpy(depth,d.depth.data,d.pixels*sizeof(float),cudaMemcpyDeviceToHost),"T16 CUDA depth download");cancelled();
}
} // namespace t16
