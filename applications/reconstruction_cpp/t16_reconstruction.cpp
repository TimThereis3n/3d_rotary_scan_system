#include "t16_reconstruction.h"
#include "t16_cuda.h"
#if RECONSTRUCTION_HAS_CUDA
#include "cuda_phase.h"
#endif
#include <Eigen/Dense>
#include <hdf5.h>
#include <opencv2/imgcodecs.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <chrono>
#include <cstdint>
#include <deque>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <vector>
#include <utility>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#else
#include <openssl/evp.h>
#endif

namespace t16 {
namespace fs=std::filesystem;
namespace {
constexpr double pi=3.14159265358979323846, cycle=32*pi;
constexpr float missing=std::numeric_limits<float>::quiet_NaN();
double modulo(double a,double b) { return a-b*std::floor(a/b); }
void require(bool ok,const std::string& message) { if(!ok) throw std::runtime_error(message); }
void cancelled(const fs::path& file) {
    if(!file.empty() && fs::exists(file)) throw std::runtime_error("T16 reconstruction cancelled.");
}
struct H5 {
    hid_t id;
    explicit H5(const fs::path& file):id(H5Fopen(file.string().c_str(),H5F_ACC_RDONLY,H5P_DEFAULT)) {
        require(id>=0,"Cannot open T16 calibration.");
    }
    ~H5(){H5Fclose(id);}
    template<class T> std::vector<T> read(const char* name,hid_t type,std::size_t count) const {
        hid_t dataset=H5Dopen2(id,name,H5P_DEFAULT);require(dataset>=0,std::string("Missing T16 dataset: ")+name);
        hid_t space=H5Dget_space(dataset);const auto n=H5Sget_simple_extent_npoints(space);H5Sclose(space);
        if(n!=static_cast<hssize_t>(count)){H5Dclose(dataset);throw std::runtime_error(std::string("Invalid T16 dataset size: ")+name);}
        std::vector<T> values(count);const auto status=H5Dread(dataset,type,H5S_ALL,H5S_ALL,H5P_DEFAULT,values.data());
        H5Dclose(dataset);require(status>=0,std::string("Cannot read T16 dataset: ")+name);return values;
    }
};
std::string sha256(const fs::path& file) {
#ifdef _WIN32
    BCRYPT_ALG_HANDLE algorithm=nullptr;BCRYPT_HASH_HANDLE hash=nullptr;
    require(BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0)>=0,"Cannot open SHA256 provider.");
    struct Guard{BCRYPT_ALG_HANDLE a;BCRYPT_HASH_HANDLE& h;~Guard(){if(h)BCryptDestroyHash(h);BCryptCloseAlgorithmProvider(a,0);}} guard{algorithm,hash};
    require(BCryptCreateHash(algorithm,&hash,nullptr,0,nullptr,0,0)>=0,"Cannot create SHA256 hash.");
    std::ifstream input(file,std::ios::binary);require(bool(input),"Cannot hash T16 calibration.");
    std::vector<unsigned char> buffer(1024*1024);
    while(input){input.read(reinterpret_cast<char*>(buffer.data()),buffer.size());const auto n=input.gcount();
        if(n)require(BCryptHashData(hash,buffer.data(),static_cast<ULONG>(n),0)>=0,"SHA256 read failed.");}
    require(input.eof(),"Calibration hash read error.");std::array<unsigned char,32> digest{};
    require(BCryptFinishHash(hash,digest.data(),static_cast<ULONG>(digest.size()),0)>=0,"Cannot finish SHA256.");
#else
    using Context=std::unique_ptr<EVP_MD_CTX,decltype(&EVP_MD_CTX_free)>;
    Context context(EVP_MD_CTX_new(),EVP_MD_CTX_free);
    require(context && EVP_DigestInit_ex(context.get(),EVP_sha256(),nullptr)==1,"Cannot initialize SHA256.");
    std::ifstream input(file,std::ios::binary);require(bool(input),"Cannot hash T16 calibration.");
    std::vector<unsigned char> buffer(1024*1024);
    while(input){input.read(reinterpret_cast<char*>(buffer.data()),buffer.size());const auto n=input.gcount();
        if(n)require(EVP_DigestUpdate(context.get(),buffer.data(),static_cast<std::size_t>(n))==1,"SHA256 read failed.");}
    require(input.eof(),"Calibration hash read error.");std::array<unsigned char,32> digest{};unsigned int size=0;
    require(EVP_DigestFinal_ex(context.get(),digest.data(),&size)==1 && size==digest.size(),"Cannot finish SHA256.");
#endif
    std::ostringstream text;text<<std::hex<<std::setfill('0');for(auto c:digest)text<<std::setw(2)<<int(c);return text.str();
}
cv::Mat blank(int h,int w){return cv::Mat(h,w,CV_32F,cv::Scalar(missing));}
struct Frames {
    std::array<cv::Mat,4> ps;
    std::array<cv::Mat,5> a,b;
    cv::Mat white,black,wrapped,phase,candidate,optical;
};
void decodePixels(Frames& f,int h,int w,const PhaseParameters& options) {
    const double minModulation=options.minModulation,minContrast=options.minContrast,
        grayConfidence=options.grayConfidence,saturation=options.saturation,
        minNormalized=options.minNormalized,maxClosure=options.maxClosure;
    const bool opticalQuality=options.opticalQuality;
    for(int r=0;r<h;++r)for(int c=0;c<w;++c){
        const double i1=f.ps[0].at<std::uint8_t>(r,c),i2=f.ps[1].at<std::uint8_t>(r,c),
            i3=f.ps[2].at<std::uint8_t>(r,c),i4=f.ps[3].at<std::uint8_t>(r,c);
        const double wrapped=modulo(std::atan2(i4-i2,i1-i3),2*pi),amplitude=.5*std::hypot(i4-i2,i1-i3);
        const double black=f.black.at<std::uint8_t>(r,c),white=f.white.at<std::uint8_t>(r,c),contrast=white-black;
        const double closure=std::abs(i1+i3-i2-i4)/std::max(4*amplitude,1.);
        const bool quality=i1<saturation && i2<saturation && i3<saturation && i4<saturation &&
            contrast>=minContrast && black<saturation && white<saturation &&
            (!opticalQuality || (2*amplitude/std::max(contrast,1.)>=minNormalized && closure<=maxClosure));
        int word=0,weakMask=0,weakCount=0,prefix=0,idx=0;bool unsaturated=true;
        for(int bit=0;bit<5;++bit){const int a=f.a[bit].at<std::uint8_t>(r,c),b=f.b[bit].at<std::uint8_t>(r,c);
            const bool weak=.5*std::abs(a-b)<=grayConfidence*std::max(contrast,0.);
            word=2*word+(a>b);weakMask|=int(weak)<<(4-bit);weakCount+=weak;unsaturated=unsaturated && a<saturation && b<saturation;
            prefix^=a>b;idx=2*idx+prefix;
        }
        f.wrapped.at<float>(r,c)=static_cast<float>(wrapped);
        if(quality && unsaturated && amplitude>=4 && amplitude>0)f.candidate.at<float>(r,c)=static_cast<float>(wrapped);
        int other=0;prefix=0;for(int bit=4;bit>=0;--bit){prefix^=((word^weakMask)>>bit)&1;other=2*other+prefix;}
        const double q=(idx+.5)/2-wrapped/(2*pi),qo=(other+.5)/2-wrapped/(2*pi);
        const double k=std::round(q),ko=std::round(qo);
        const bool stable=modulo(k-ko,16)==0 && .5-std::abs(q-k)>.05/(2*pi) && .5-std::abs(qo-ko)>.05/(2*pi);
        if(quality && unsaturated && amplitude>=minModulation && amplitude>0 && (weakCount==0 || (weakCount==1 && stable))){
            f.phase.at<float>(r,c)=static_cast<float>(modulo(wrapped+2*pi*k,cycle));f.optical.at<std::uint8_t>(r,c)=255;
        }
    }
}
struct Line {double slope=0,intercept=0,rms=0;};
Line fitLine(const std::vector<int>& columns,int first,int last,int origin,const cv::Mat& depth,int row) {
    double sx=0,sy=0,sxx=0,sxy=0;const int n=last-first+1;
    for(int i=first;i<=last;++i){const double x=columns[i]-origin,y=depth.at<float>(row,columns[i]);sx+=x;sy+=y;sxx+=x*x;sxy+=x*y;}
    Line line;line.slope=(n*sxy-sx*sy)/(n*sxx-sx*sx);line.intercept=(sy-line.slope*sx)/n;
    double ss=0;for(int i=first;i<=last;++i){const double delta=line.intercept+line.slope*(columns[i]-origin)-depth.at<float>(row,columns[i]);ss+=delta*delta;}
    line.rms=std::sqrt(ss/n);return line;
}
} // namespace

struct Reconstruction::Impl {
    int h=0,w=0,order=0;
    double margin=0,reference=0,inverseScale=0;
    cv::Mat K,radial,tangent,coeff,terms,center,scale,bounds,roi,normals,distances;
    double minModulation=0,minContrast=0,grayConfidence=0,saturation=0,minNormalized=0,maxClosure=0;
    bool opticalQuality=true;
    std::string backend="cpu";
#if RECONSTRUCTION_HAS_CUDA
    std::unique_ptr<CudaReconstruction> gpu;
#endif
    std::vector<float> pmin,pmax,pcenter,pscale,zmin,zmax,polynomial;
    std::vector<std::uint8_t> valid;

    Impl(const fs::path& calibration,const fs::path& runtime,const std::string& requested) {
        cv::FileStorage f(runtime.string(),cv::FileStorage::READ);require(f.isOpened(),"Cannot open T16 runtime YAML.");
        require(std::string(f["format"])=="pst16_native_v1","Not a T16 native runtime configuration.");
        require(std::string(f["depth_calibration_sha256"])==sha256(calibration),"T16 calibration/model SHA256 mismatch.");
        f["image_height"]>>h;f["image_width"]>>w;f["poly_order"]>>order;
        require(h>0 && w>0 && (order==1 || order==2),"Invalid T16 image size/polynomial order.");
        f["K"]>>K;f["radial"]>>radial;f["tangential"]>>tangent;
        f["model_coeff"]>>coeff;f["model_terms"]>>terms;f["pixel_center"]>>center;f["pixel_scale"]>>scale;
        f["depth_bounds"]>>bounds;f["board_roi"]>>roi;f["plane_normals"]>>normals;f["plane_distances"]>>distances;
        f["phase_search_margin"]>>margin;f["reference_depth_mm"]>>reference;f["inverse_depth_scale"]>>inverseScale;
        f["phase_minModulation"]>>minModulation;f["phase_minContrast"]>>minContrast;
        f["phase_grayConfidence"]>>grayConfidence;f["phase_saturationValue"]>>saturation;
        f["phase_minNormalizedModulation"]>>minNormalized;f["phase_maxFourStepClosure"]>>maxClosure;
        int optical=1;f["phase_opticalQuality"]>>optical;opticalQuality=optical!=0;
        double range=0;f["cycle_range_rad"]>>range;
        require(std::abs(range-cycle)<1e-8 && terms.cols==3 && terms.rows==coeff.rows && coeff.cols==1,
                "Invalid T16 continuous model dimensions/range.");
        require(K.rows==3 && K.cols==3 && radial.total()>=2 && tangent.total()==2 && center.total()==2 &&
                scale.total()==2 && bounds.total()==2 && roi.total()==4 && normals.cols==3 && normals.rows==distances.rows,
                "Incomplete T16 camera/model metadata.");
        H5 source(calibration);auto size=source.read<double>("/info/imageSize",H5T_NATIVE_DOUBLE,2);
        require(size[0]==h && size[1]==w,"T16 calibration image size mismatch.");
        require(source.read<std::uint8_t>("/info/completed",H5T_NATIVE_UINT8,1)[0]!=0,"T16 calibration is incomplete.");
        const std::size_t n=static_cast<std::size_t>(h)*w;
        valid=source.read<std::uint8_t>("/valid_mask",H5T_NATIVE_UINT8,n);
        pmin=source.read<float>("/phase_min",H5T_NATIVE_FLOAT,n);pmax=source.read<float>("/phase_max",H5T_NATIVE_FLOAT,n);
        pcenter=source.read<float>("/phase_center",H5T_NATIVE_FLOAT,n);pscale=source.read<float>("/phase_scale",H5T_NATIVE_FLOAT,n);
        zmin=source.read<float>("/depth_min",H5T_NATIVE_FLOAT,n);zmax=source.read<float>("/depth_max",H5T_NATIVE_FLOAT,n);
        polynomial=source.read<float>("/coeffs_map",H5T_NATIVE_FLOAT,n*(order+1));
        require(requested=="auto" || requested=="cpu" || requested=="cuda","Invalid T16 reconstruction backend.");
#if RECONSTRUCTION_HAS_CUDA
        if(requested!="cpu") {
            std::string reason;
            if(recon::cudaPhaseAvailable(reason)) {
                gpu=std::make_unique<CudaReconstruction>(w,h);gpu->setModel(cudaModel());backend="cuda";
            } else require(requested!="cuda","T16 CUDA unavailable: "+reason);
        }
#else
        require(requested!="cuda","T16 CUDA support was not built.");
#endif
    }
#if RECONSTRUCTION_HAS_CUDA
    ContinuousModel cudaModel()const {
        ContinuousModel m;m.width=w;m.height=h;m.terms=coeff.rows;m.planes=normals.rows;
        m.reference=reference;m.inverseScale=inverseScale;
        for(int j=0;j<2;++j){m.bounds[j]=bounds.at<double>(j);m.tangent[j]=tangent.at<double>(j);}
        for(int j=0;j<4;++j)m.roi[j]=roi.at<double>(j);
        m.intrinsics={{K.at<double>(0,0),K.at<double>(1,1),K.at<double>(0,2),K.at<double>(1,2),K.at<double>(0,1)}};
        m.radialTerms=static_cast<int>(std::min<std::size_t>(3,radial.total()));
        for(int j=0;j<m.radialTerms;++j)m.radial[j]=radial.at<double>(j);
        for(int j=0;j<coeff.rows;++j) {
            m.coefficients.push_back(coeff.at<double>(j));m.depthPowers.push_back(static_cast<int>(terms.at<double>(j,2)));
            for(int c=0;c<w;++c)m.xPowers.push_back(std::pow((c-center.at<double>(0))/scale.at<double>(0),terms.at<double>(j,0)));
            for(int r=0;r<h;++r)m.yPowers.push_back(std::pow((r-center.at<double>(1))/scale.at<double>(1),terms.at<double>(j,1)));
        }
        for(int j=0;j<normals.rows;++j){m.distances.push_back(distances.at<double>(j));
            for(int k=0;k<3;++k)m.normals.push_back(normals.at<double>(j,k));}
        return m;
    }
#endif
    std::size_t index(int r,int c)const{return static_cast<std::size_t>(c)*h+r;}
    std::array<double,2> ray(int row,int col)const {
        const double yd=(row+1-K.at<double>(1,2))/K.at<double>(1,1);
        const double xd=(col+1-K.at<double>(0,2)-K.at<double>(0,1)*yd)/K.at<double>(0,0);
        double x=xd,y=yd;
        for(int i=0;i<8;++i){const double r2=x*x+y*y;
            double factor=1+radial.at<double>(0)*r2+radial.at<double>(1)*r2*r2;
            if(radial.total()>2)factor+=radial.at<double>(2)*r2*r2*r2;
            const double dx=2*tangent.at<double>(0)*x*y+tangent.at<double>(1)*(r2+2*x*x);
            const double dy=tangent.at<double>(0)*(r2+2*y*y)+2*tangent.at<double>(1)*x*y;
            x=(xd-dx)/factor;y=(yd-dy)/factor;
        }return {{x,y}};
    }
    Frames decode(const fs::path& folder,const fs::path& cancelFile)const {
        require(!fs::exists(folder/"GC6.bmp") && !fs::exists(folder/"GC6_inv.bmp"),
                "This folder contains legacy T40 images; T16 requires its matching 16-frame capture.");
        Frames f;
        auto read=[&](const std::string& name){auto image=cv::imread((folder/name).string(),cv::IMREAD_GRAYSCALE);
            require(!image.empty() && image.type()==CV_8U && image.rows==h && image.cols==w,"Invalid/missing T16 image: "+(folder/name).string());return image;};
        for(int i=0;i<4;++i)f.ps[i]=read("PS"+std::to_string(i+1)+".bmp");
        for(int i=0;i<5;++i){f.a[i]=read("GC"+std::to_string(i+1)+".bmp");f.b[i]=read("GC"+std::to_string(i+1)+"_inv.bmp");}
        f.black=read("Black.bmp");f.white=read("White.bmp");
        f.wrapped=blank(h,w);f.candidate=blank(h,w);f.phase=blank(h,w);f.optical=cv::Mat::zeros(h,w,CV_8U);
        const PhaseParameters parameters{minModulation,minContrast,grayConfidence,saturation,minNormalized,maxClosure,opticalQuality};
#if RECONSTRUCTION_HAS_CUDA
        if(gpu) {
            std::array<const std::uint8_t*,16> input{};
            for(int j=0;j<4;++j)input[j]=f.ps[j].ptr<std::uint8_t>();
            input[4]=f.black.ptr<std::uint8_t>();input[5]=f.white.ptr<std::uint8_t>();
            for(int j=0;j<5;++j){input[6+2*j]=f.a[j].ptr<std::uint8_t>();input[7+2*j]=f.b[j].ptr<std::uint8_t>();}
            gpu->decode(input,parameters,f.wrapped.ptr<float>(),f.candidate.ptr<float>(),f.phase.ptr<float>(),
                        f.optical.ptr<std::uint8_t>(),[&]{cancelled(cancelFile);});
        } else
#endif
        decodePixels(f,h,w,parameters);
        cancelled(cancelFile);
        // Detect the known grouped/append naming mismatch before accepting a cloud.
        auto score=[&](const std::array<cv::Mat,4>& images){std::vector<double> errors;int pass=0;
            for(int r=0;r<h;r+=8)for(int c=0;c<w;c+=8){double v[4];bool ok=f.white.at<std::uint8_t>(r,c)-f.black.at<std::uint8_t>(r,c)>=20;
                for(int j=0;j<4;++j){v[j]=images[j].at<std::uint8_t>(r,c);ok=ok && v[j]<245;}
                const double amp=.5*std::hypot(v[3]-v[1],v[0]-v[2]);if(!ok || amp<8)continue;
                const double e=std::abs(v[0]+v[2]-v[1]-v[3])/std::max(4*amp,1.);errors.push_back(e);pass+=e<=.2;
            }
            double median=0;if(!errors.empty()){std::sort(errors.begin(),errors.end());median=(errors[(errors.size()-1)/2]+errors[errors.size()/2])/2;}
            return std::array<double,3>{{double(errors.size()),median,errors.empty()?0:double(pass)/errors.size()}};};
        const auto current=score(f.ps);
        if(current[0]>=100 && current[1]>.15 && current[2]<.5){
            for(const auto& alternative:{std::array<cv::Mat,4>{{f.ps[2],f.ps[3],f.a[4],f.b[4]}},std::array<cv::Mat,4>{{f.b[3],f.b[4],f.ps[0],f.ps[1]}}}){
                const auto other=score(alternative);require(!(other[0]>=100 && other[1]<.05 && other[2]>.9 && other[2]>current[2]+.4),"T16 frame order mismatch: correct grouped/append image naming before reconstruction.");
            }
        }
        return f;
    }
    double evaluate(double phase,std::size_t id)const {
        const double low=std::ceil((double(pmin[id])-margin-phase)/cycle),high=std::floor((double(pmax[id])+margin-phase)/cycle);
        if(!std::isfinite(low) || low!=high)return missing;
        const double normalized=(phase+cycle*low-pcenter[id])/pscale[id];double z=polynomial[id];
        const std::size_t n=static_cast<std::size_t>(h)*w;
        for(int j=1;j<=order;++j)z=z*normalized+polynomial[j*n+id];
        return std::isfinite(z) && z>0 && z>=zmin[id]-2. && z<=zmax[id]+2.?z:missing;
    }
    float mapPixel(double phase,int r,int c)const {
        const auto id=index(r,c);if(valid[id])return static_cast<float>(evaluate(phase,id));
        int lo=c-1,hi=c+1;while(lo>=0 && c-lo<=17 && !valid[index(r,lo)])--lo;
        while(hi<w && hi-c<=17 && !valid[index(r,hi)])++hi;
        if(lo<0 || hi>=w || hi-lo-1>16)return missing;
        const double zl=evaluate(phase,index(r,lo)),zr=evaluate(phase,index(r,hi));
        return std::abs(zl-zr)<=3.5?static_cast<float>(zl+double(c-lo)/(hi-lo)*(zr-zl)):missing;
    }
    cv::Mat pixelDepth(Frames& f,const fs::path& cancelFile)const {
        cv::Mat depth=blank(h,w);
        for(int r=0;r<h;++r){if(r%128==0)cancelled(cancelFile);for(int c=0;c<w;++c)
            if(std::isfinite(f.phase.at<float>(r,c)))depth.at<float>(r,c)=mapPixel(f.phase.at<float>(r,c),r,c);}
        // A neighbor prior chooses only the cycle number; the output remains a
        // measurement at the target pixel, never an interpolated depth.
        for(int r=0;r<h;++r){std::vector<int> cols;for(int c=0;c<w;++c)if(std::isfinite(depth.at<float>(r,c)))cols.push_back(c);
            if(cols.size()<4)continue;std::vector<double> p,z,slope,dp,dz;std::vector<int> gap;
            for(int c:cols){p.push_back(f.phase.at<float>(r,c));z.push_back(depth.at<float>(r,c));}
            for(std::size_t j=0;j+1<cols.size();++j){gap.push_back(cols[j+1]-cols[j]);dp.push_back(modulo(p[j+1]-p[j]+cycle/2,cycle)-cycle/2);slope.push_back(dp.back()/gap.back());dz.push_back(std::abs(z[j+1]-z[j]));}
            auto anchor=[&](std::size_t j){return gap[j]<=3 && std::abs(slope[j])<=.45 && dz[j]<=.4;};
            for(std::size_t j=1;j+2<cols.size();++j){if(gap[j]<2 || gap[j]>13 || dz[j]>.8 || !anchor(j-1) || !anchor(j+1))continue;
                const int lo=cols[j],hi=cols[j+1],a=f.white.at<std::uint8_t>(r,lo),b=f.white.at<std::uint8_t>(r,hi);bool gray=std::abs(a-b)<=24;
                for(int c=lo+1;c<hi;++c){const int g=f.white.at<std::uint8_t>(r,c);gray=gray && g>=std::max(20,std::min(a,b)-18) && g<=std::max(a,b)+18;}
                if(!gray)continue;
                for(int c=lo+1;c<hi;++c){if(f.optical.at<std::uint8_t>(r,c))continue;const double wrapped=f.candidate.at<float>(r,c);if(!std::isfinite(wrapped))continue;
                    const double left=p[j]+slope[j-1]*(c-lo),right=p[j]+dp[j]+slope[j+1]*(c-hi);
                    const double kl=std::round((left-wrapped)/(2*pi)),kr=std::round((right-wrapped)/(2*pi)),lifted=wrapped+2*pi*kl;
                    if(kl!=kr || std::abs(lifted-left)>.65 || std::abs(lifted-right)>.65)continue;
                    const float phase=static_cast<float>(modulo(lifted,cycle)),prior=static_cast<float>(z[j]+(z[j+1]-z[j])*(c-lo)/gap[j]);
                    const float measured=mapPixel(phase,r,c);
                    if(!std::isfinite(depth.at<float>(r,c)) && std::abs(measured-prior)<=.6){depth.at<float>(r,c)=measured;f.phase.at<float>(r,c)=phase;}
                }
            }
        }return depth;
    }
    std::array<double,3> parts(int row,int col)const {
        const double x=(col-center.at<double>(0))/scale.at<double>(0),y=(row-center.at<double>(1))/scale.at<double>(1);
        std::array<double,3> p{{0,0,0}};
        for(int j=0;j<coeff.rows;++j)p[static_cast<int>(terms.at<double>(j,2))]+=coeff.at<double>(j)*std::pow(x,terms.at<double>(j,0))*std::pow(y,terms.at<double>(j,1));
        return p;
    }
    double predict(double z,int row,int col)const {
        const auto p=parts(row,col);const double q=(1/z-1/reference)/inverseScale;return p[0]+p[1]*q+p[2]*q*q;
    }
    float continuous(float phase,float prior,int row,int col)const {
        if(!std::isfinite(phase))return missing;
        const auto p=parts(row,col);const bool extra=!std::isfinite(prior);double zref=prior,lo=0,hi=0;
        if(extra){const auto direction=ray(row,col);lo=std::numeric_limits<double>::infinity();hi=-lo;
            for(int j=0;j<normals.rows;++j){const double z=distances.at<double>(j)/(normals.at<double>(j,0)*direction[0]+normals.at<double>(j,1)*direction[1]+normals.at<double>(j,2));lo=std::min(lo,z);hi=std::max(hi,z);}
            zref=(lo+hi)/2;
        }
        double q=(1/zref-1/reference)/inverseScale;const double predicted=p[0]+p[1]*q+p[2]*q*q;
        double lifted=phase+cycle*std::round((predicted-phase)/cycle);
        if(extra){const double ql=(1/lo-1/reference)/inverseScale,qh=(1/hi-1/reference)/inverseScale;
            const double pl=p[0]+p[1]*ql+p[2]*ql*ql,ph=p[0]+p[1]*qh+p[2]*qh*qh;
            const double lower=std::ceil((std::min(pl,ph)-phase)/cycle),upper=std::floor((std::max(pl,ph)-phase)/cycle);
            if(lower!=upper || col+1<roi.at<double>(0) || col+1>roi.at<double>(2) || row+1<roi.at<double>(1) || row+1>roi.at<double>(3) || (p[1]+2*p[2]*ql)*(p[1]+2*p[2]*qh)<=0)return missing;
            lifted=phase+cycle*lower;
        }
        for(int i=0;i<6;++i){const double derivative=p[1]+2*p[2]*q;if(!std::isfinite(derivative) || std::abs(derivative)<=1e-8)return missing;q-=(p[0]+p[1]*q+p[2]*q*q-lifted)/derivative;}
        const double z=1/(1/reference+inverseScale*q),residual=std::abs(p[0]+p[1]*q+p[2]*q*q-lifted);
        if(!std::isfinite(z) || z<bounds.at<double>(0) || z>bounds.at<double>(1) || residual>=1e-6 || (extra && (z<lo || z>hi)))return missing;
        return static_cast<float>(z);
    }
    bool grayAccept(float phase,float wrapped,int row,int col,const Frames& f)const {
        const double contrast=std::max(double(f.white.at<std::uint8_t>(row,col))-f.black.at<std::uint8_t>(row,col),1.);
        const int half=static_cast<int>(std::floor(modulo(phase,cycle)/pi));
        for(int offset=-1;offset<=1;++offset){const int candidate=(half+offset+32)%32,gray=candidate^(candidate>>1);bool conflict=false;
            for(int bit=0;bit<5;++bit){const double difference=(double(f.a[bit].at<std::uint8_t>(row,col))-f.b[bit].at<std::uint8_t>(row,col))/contrast;
                conflict=conflict || ((difference>0)!=bool((gray>>(4-bit))&1) && std::abs(difference)>.2);}
            const double distance=std::abs(modulo(double(phase)-(candidate+.5)*pi+16*pi,cycle)-16*pi);
            if(!conflict && distance<=pi/2+.05)return true;
        }(void)wrapped;return false;
    }
    std::pair<cv::Mat,cv::Mat> seam(const cv::Mat& input,const Frames& f,bool vertical)const {
        cv::Mat depth=vertical?input.t():input,wrapped=vertical?f.candidate.t():f.candidate,white=vertical?f.white.t():f.white;
        cv::Mat out=blank(depth.rows,depth.cols),phase=blank(depth.rows,depth.cols);
        for(int r=0;r<depth.rows;++r){std::vector<int> cols;for(int c=0;c<depth.cols;++c)if(std::isfinite(depth.at<float>(r,c)))cols.push_back(c);
            for(int j=0;j+1<static_cast<int>(cols.size());++j){const int lo=cols[j],hi=cols[j+1];if(hi-lo<2 || hi-lo>41 || std::abs(depth.at<float>(r,lo)-depth.at<float>(r,hi))>.8)continue;
                int a=std::max(0,j-7),b=std::min(j+8,static_cast<int>(cols.size())-1);while(a<j && cols[a]<lo-10)++a;while(b>j+1 && cols[b]>hi+10)--b;
                if(j-a+1<4 || b-j<4)continue;const auto left=fitLine(cols,a,j,lo,depth,r),right=fitLine(cols,j+1,b,hi,depth,r);
                if(std::max(left.rms,right.rms)>.12)continue;bool agree=true;
                for(int c=lo+1;c<hi;++c)if(std::abs(left.intercept+left.slope*(c-lo)-right.intercept-right.slope*(c-hi))>.35){agree=false;break;}
                const int wa=white.at<std::uint8_t>(r,lo),wb=white.at<std::uint8_t>(r,hi);if(!agree || std::abs(wa-wb)>24)continue;
                for(int c=lo+1;c<hi;++c){const int gray=white.at<std::uint8_t>(r,c);const double wphase=wrapped.at<float>(r,c);
                    if(!std::isfinite(wphase) || gray<std::max(20,std::min(wa,wb)-18) || gray>std::max(wa,wb)+18)continue;
                    const double prior=(left.intercept+left.slope*(c-lo)+right.intercept+right.slope*(c-hi))/2;
                    const int row=vertical?c:r,col=vertical?r:c;const double expected=predict(prior,row,col),measured=wphase+2*pi*std::round((expected-wphase)/(2*pi));
                    if(std::abs(measured-expected)>.35)continue;const float p=static_cast<float>(modulo(measured,cycle)),zprior=static_cast<float>(prior),z=continuous(p,zprior,row,col);
                    if(std::abs(z-zprior)<=.4){out.at<float>(r,c)=z;phase.at<float>(r,c)=p;}
                }
            }
        }
        if(vertical)return {out.t(),phase.t()};return {out,phase};
    }
    void recoverSeams(cv::Mat& depth,const Frames& f)const {
        const auto horizontal=seam(depth,f,false),vertical=seam(depth,f,true);
        std::size_t count=0;
        for(int r=0;r<h;++r)for(int c=0;c<w;++c){const float a=horizontal.first.at<float>(r,c),b=vertical.first.at<float>(r,c);
            if(!std::isfinite(a) && !std::isfinite(b))continue;if(std::isfinite(a) && std::isfinite(b) && std::abs(a-b)>.1)continue;
            const float z=std::isfinite(a)?a:b,p=std::isfinite(a)?horizontal.second.at<float>(r,c):vertical.second.at<float>(r,c);
            if(grayAccept(p,f.candidate.at<float>(r,c),r,c,f)){depth.at<float>(r,c)=z;++count;}
        }std::cout<<"[T16] continuous seam recovery: "<<count<<std::endl;
    }
    void recoverQuadratic(cv::Mat& depth,const cv::Mat& anchors,const Frames& f,const fs::path& cancelFile)const {
        // imfill(BW,'holes'): four-connected flood fill of invalid border pixels.
        cv::Mat exterior=cv::Mat::zeros(h,w,CV_8U);std::deque<cv::Point> queue;
        auto push=[&](int r,int c){if(r>=0 && c>=0 && r<h && c<w && !exterior.at<std::uint8_t>(r,c) && !std::isfinite(depth.at<float>(r,c))){exterior.at<std::uint8_t>(r,c)=255;queue.emplace_back(c,r);}};
        for(int r=0;r<h;++r){push(r,0);push(r,w-1);}for(int c=0;c<w;++c){push(0,c);push(h-1,c);}
        while(!queue.empty()){const auto p=queue.front();queue.pop_front();push(p.y-1,p.x);push(p.y+1,p.x);push(p.y,p.x-1);push(p.y,p.x+1);}
        std::vector<cv::Point> targets;for(int c=0;c<w;++c)for(int r=0;r<h;++r)if(!exterior.at<std::uint8_t>(r,c) && !std::isfinite(depth.at<float>(r,c)) && std::isfinite(f.candidate.at<float>(r,c)))targets.emplace_back(c,r);
        // Each target is independent within a radius. Use bytes rather than
        // packed vector<bool> bits so different workers never share a write.
        std::vector<std::uint8_t> mask(targets.size(),0),blocked(targets.size(),0);std::vector<float> phases(targets.size(),missing);
        require(targets.size()<=static_cast<std::size_t>(std::numeric_limits<int>::max()),"Too many T16 recovery targets.");
        using V=Eigen::Matrix<double,6,1>;using M=Eigen::Matrix<double,6,6>;
        struct Neighbor{int dx,dy;V b;double weight;};
        for(int radius:{6,10,16,24}){cancelled(cancelFile);std::vector<Neighbor> neighbors;
            for(int dx=-radius;dx<=radius;++dx)for(int dy=-radius;dy<=radius;++dy){const double u=double(dx)/radius,v=double(dy)/radius;V b;b<<1,u,v,u*u,u*v,v*v;neighbors.push_back({dx,dy,b,std::exp(-(dx*dx+dy*dy)/(2*std::pow(radius*.6,2)))});}
            std::atomic<std::size_t> accepted{0};
            cv::parallel_for_(cv::Range(0,static_cast<int>(targets.size())),[&](const cv::Range& range){
            std::size_t localAccepted=0;
            for(int item=range.start;item<range.end;++item){const auto id=static_cast<std::size_t>(item);if(id%256==0)cancelled(cancelFile);const auto target=targets[id];
                std::array<M,4> matrices;std::array<V,4> rhs;double zz[4]={},weight[4]={};int counts[4]={};
                for(int s=0;s<4;++s){matrices[s].setZero();rhs[s].setZero();}
                for(const auto& neighbor:neighbors){const int r=target.y+neighbor.dy,c=target.x+neighbor.dx;if(r<0 || c<0 || r>=h || c>=w)continue;const double z=anchors.at<float>(r,c);if(!std::isfinite(z))continue;
                    const bool sides[4]={neighbor.dx<0,neighbor.dx>0,neighbor.dy<0,neighbor.dy>0};
                    const M a=neighbor.weight*neighbor.b*neighbor.b.transpose();const V b=neighbor.weight*z*neighbor.b;
                    for(int s=0;s<4;++s)if(sides[s]){matrices[s]+=a;rhs[s]+=b;zz[s]+=neighbor.weight*z*z;weight[s]+=neighbor.weight;++counts[s];}
                }
                double estimates[4]={missing,missing,missing,missing};
                for(int s=0;s<4;++s){if(counts[s]<25)continue;Eigen::SelfAdjointEigenSolver<M> eigen(matrices[s]);
                    if(eigen.info()!=Eigen::Success || eigen.eigenvalues()[0]<=1e-5 || eigen.eigenvalues()[5]>=1e5*eigen.eigenvalues()[0])continue;
                    const V solution=matrices[s].partialPivLu().solve(rhs[s]);
                    // Re-evaluate residuals directly, avoiding cancellation of
                    // large z^2 sums near the strict 0.12mm acceptance gate.
                    double squared=0;
                    for(const auto& neighbor:neighbors){const bool side=s==0?neighbor.dx<0:s==1?neighbor.dx>0:s==2?neighbor.dy<0:neighbor.dy>0;if(!side)continue;
                        const int r=target.y+neighbor.dy,c=target.x+neighbor.dx;if(r<0 || c<0 || r>=h || c>=w)continue;const double z=anchors.at<float>(r,c);if(!std::isfinite(z))continue;
                        const double delta=neighbor.b.dot(solution)-z;squared+=neighbor.weight*delta*delta;
                    }if(std::sqrt(squared/weight[s])<=.12)estimates[s]=solution[0];
                }
                double pair[2]={missing,missing};for(int s=0;s<2;++s)if(std::isfinite(estimates[2*s]) && std::isfinite(estimates[2*s+1]) && std::abs(estimates[2*s]-estimates[2*s+1])<=.25)pair[s]=(estimates[2*s]+estimates[2*s+1])/2;
                const bool a=std::isfinite(pair[0]),b=std::isfinite(pair[1]);if((!a && !b) || (a && b && std::abs(pair[0]-pair[1])>.1))continue;
                const double prior=b?pair[1]:pair[0],expected=predict(prior,target.y,target.x),wrapped=f.candidate.at<float>(target.y,target.x);
                const double measured=wrapped+2*pi*std::round((expected-wrapped)/(2*pi));if(std::abs(measured-expected)>.35)continue;
                const float phase=static_cast<float>(modulo(measured,cycle)),zprior=static_cast<float>(prior),z=continuous(phase,zprior,target.y,target.x);
                if(!(std::abs(z-zprior)<=.4))continue;
                if(mask[id] && std::abs(depth.at<float>(target.y,target.x)-z)>.1)blocked[id]=true;
                if(blocked[id]){mask[id]=false;depth.at<float>(target.y,target.x)=missing;phases[id]=missing;continue;}
                if(!mask[id]){depth.at<float>(target.y,target.x)=z;phases[id]=phase;mask[id]=true;}++localAccepted;
            }
            accepted.fetch_add(localAccepted,std::memory_order_relaxed);
            },8);
            std::cout<<"[T16] quadratic radius "<<radius<<": "<<accepted.load()<<" accepted observations"<<std::endl;
        }
        std::size_t count=0;for(std::size_t id=0;id<targets.size();++id)if(mask[id]){const auto p=targets[id];
            if(!grayAccept(phases[id],f.candidate.at<float>(p.y,p.x),p.y,p.x,f))depth.at<float>(p.y,p.x)=missing;else ++count;}
        std::cout<<"[T16] quadratic recovery: "<<count<<std::endl;
    }
    Result reconstruct(const fs::path& folder,const fs::path& cancelFile)const {
        auto started=std::chrono::steady_clock::now();
        auto timing=[&](const char* stage){const auto now=std::chrono::steady_clock::now();std::ostringstream text;
            text<<"[T16 timing] "<<stage<<"="<<std::fixed<<std::setprecision(6)<<std::chrono::duration<double>(now-started).count()<<" s";
            std::cout<<text.str()<<std::endl;started=now;};
        std::cout<<"[T16 backend] "<<backend<<" (phase decode and continuous depth; recovery on CPU)"<<std::endl;
        cancelled(cancelFile);auto frames=decode(folder,cancelFile);timing("decode");auto prior=pixelDepth(frames,cancelFile);timing("pixel_depth");
        Result out;out.phase=frames.phase;out.depth=blank(h,w);out.evidence=cv::Mat::zeros(h,w,CV_8U);
#if RECONSTRUCTION_HAS_CUDA
        if(gpu)gpu->continuous(frames.phase.ptr<float>(),prior.ptr<float>(),out.depth.ptr<float>(),[&]{cancelled(cancelFile);});
        else
#endif
        cv::parallel_for_(cv::Range(0,h),[&](const cv::Range& rows){
        for(int r=rows.start;r<rows.end;++r){if(r%128==0)cancelled(cancelFile);for(int c=0;c<w;++c){const float z=continuous(frames.phase.at<float>(r,c),prior.at<float>(r,c),r,c);out.depth.at<float>(r,c)=z;if(std::isfinite(z) && frames.optical.at<std::uint8_t>(r,c))out.evidence.at<std::uint8_t>(r,c)=255;}}
        },8);
        timing("continuous");const auto anchors=out.depth.clone();recoverSeams(out.depth,frames);timing("seams");
        recoverQuadratic(out.depth,anchors,frames,cancelFile);timing("quadratic");
        int count=0;for(int r=0;r<h;++r)for(int c=0;c<w;++c){
            const bool finite=std::isfinite(out.depth.at<float>(r,c));count+=finite;
            // Match the MATLAB final-mask rule, including a measured pixel
            // whose continuous depth becomes valid during seam recovery.
            out.evidence.at<std::uint8_t>(r,c)=finite && frames.optical.at<std::uint8_t>(r,c)?255:0;
        }
        out.points.create(count,3,CV_32F);int id=0;
        for(int c=0;c<w;++c)for(int r=0;r<h;++r){const double z=out.depth.at<float>(r,c);if(!std::isfinite(z))continue;const auto direction=ray(r,c);
            out.points.at<float>(id,0)=static_cast<float>(direction[0]*z);out.points.at<float>(id,1)=static_cast<float>(direction[1]*z);out.points.at<float>(id,2)=static_cast<float>(z);++id;}
        timing("point_output");std::cout<<"[T16] local points: "<<count<<std::endl;return out;
    }
};
Reconstruction::Reconstruction(const fs::path& calibration,const fs::path& runtime,const std::string& backend):data_(std::make_unique<Impl>(calibration,runtime,backend)){}
Reconstruction::~Reconstruction()=default;
Result Reconstruction::reconstruct(const fs::path& folder,const fs::path& cancelFile)const{return data_->reconstruct(folder,cancelFile);}
void runCudaSelfTests() {
#if RECONSTRUCTION_HAS_CUDA
    constexpr int h=129,w=263;
    Frames f;
    for(auto& p:f.ps)p=cv::Mat(h,w,CV_8U);
    for(auto& p:f.a)p=cv::Mat(h,w,CV_8U);
    for(auto& p:f.b)p=cv::Mat(h,w,CV_8U);
    f.black=cv::Mat(h,w,CV_8U);f.white=cv::Mat(h,w,CV_8U);
    std::array<std::uint8_t*,16> planes{};
    for(int j=0;j<4;++j)planes[j]=f.ps[j].ptr<std::uint8_t>();
    planes[4]=f.black.ptr<std::uint8_t>();planes[5]=f.white.ptr<std::uint8_t>();
    for(int j=0;j<5;++j){planes[6+2*j]=f.a[j].ptr<std::uint8_t>();planes[7+2*j]=f.b[j].ptr<std::uint8_t>();}
    std::uint32_t random=123456789;
    for(int i=0;i<h*w;++i) {
        for(auto p:planes){random=random*1664525u+1013904223u;p[i]=static_cast<std::uint8_t>(random>>24);}
        if(i%3==0)continue;
        const double angle=(i%1024)*2*pi/1024;
        const int c=static_cast<int>(std::round(65*std::cos(angle))),s=static_cast<int>(std::round(65*std::sin(angle)));
        planes[0][i]=128+c;planes[1][i]=128-s;planes[2][i]=128-c;planes[3][i]=128+s;
        planes[4][i]=10;planes[5][i]=220;
        const int binary=i%32,gray=binary^(binary>>1);
        for(int j=0;j<5;++j){const bool on=(gray>>(4-j))&1;planes[6+2*j][i]=on?190:30;planes[7+2*j][i]=on?30:190;}
        if(i%11==0)planes[14][i]=planes[15][i]=100;
        if(i%23==0)planes[12][i]=planes[13][i]=100;
        if(i%31==0)planes[0][i]=245;
    }
    planes[0][0]=0;planes[1][0]=255;planes[2][0]=255;planes[3][0]=0;
    std::array<const std::uint8_t*,16> input{};std::copy(planes.begin(),planes.end(),input.begin());
    CudaReconstruction gpu(w,h);
    cv::Mat wrapped(h,w,CV_32F),candidate(h,w,CV_32F),phase(h,w,CV_32F),optical(h,w,CV_8U);
    for(int mode=0;mode<6;++mode) {
        const PhaseParameters options{mode/2==2?128.:(mode/2==1?0.:8.),20.,.05,245.,.2,.2,(mode&1)!=0};
        f.wrapped=blank(h,w);f.candidate=blank(h,w);f.phase=blank(h,w);f.optical=cv::Mat::zeros(h,w,CV_8U);
        decodePixels(f,h,w,options);
        gpu.decode(input,options,wrapped.ptr<float>(),candidate.ptr<float>(),phase.ptr<float>(),optical.ptr<std::uint8_t>(),[]{});
        const std::array<std::pair<cv::Mat,cv::Mat>,3> comparisons{{{f.wrapped,wrapped},{f.candidate,candidate},{f.phase,phase}}};
        for(const auto& pair:comparisons)
            for(int i=0;i<h*w;++i){const float a=pair.first.ptr<float>()[i],b=pair.second.ptr<float>()[i];
                require(std::isfinite(a)==std::isfinite(b) && (!std::isfinite(a) || a==b),"T16 CPU/CUDA phase or validity mismatch");}
        require(cv::countNonZero(f.optical!=optical)==0,"T16 CPU/CUDA optical evidence mismatch");
    }
    ContinuousModel m;m.width=w;m.height=h;m.terms=2;m.planes=2;m.radialTerms=2;
    m.reference=400;m.inverseScale=.001;m.bounds={{300,500}};m.roi={{2,2,w-1.,h-1.}};
    m.intrinsics={{1000,1000,w/2.,h/2.,.3}};
    m.coefficients={10,8};m.depthPowers={0,1};m.xPowers.assign(2*w,1.);m.yPowers.assign(2*h,1.);
    m.normals={0,0,1,0,0,1};m.distances={350,450};gpu.setModel(m);
    phase.setTo(10);cv::Mat prior(h,w,CV_32F,cv::Scalar(400)),depth(h,w,CV_32F);
    for(int i=0;i<h*w;++i){if(i%3==0)prior.ptr<float>()[i]=missing;if(i%7==0)phase.ptr<float>()[i]=missing;}
    gpu.continuous(phase.ptr<float>(),prior.ptr<float>(),depth.ptr<float>(),[]{});
    for(int r=0;r<h;++r)for(int c=0;c<w;++c) {
        const bool valid=std::isfinite(phase.at<float>(r,c)) &&
            (std::isfinite(prior.at<float>(r,c)) || (r>0 && r<h-1 && c>0 && c<w-1));
        require(std::isfinite(depth.at<float>(r,c))==valid && (!valid || depth.at<float>(r,c)==400),
                "T16 CUDA analytic plane, missing phase or ROI guard failed");
    }
    m.coefficients[1]=0;gpu.setModel(m);
    gpu.continuous(phase.ptr<float>(),prior.ptr<float>(),depth.ptr<float>(),[]{});
    for(int i=0;i<h*w;++i)require(!std::isfinite(depth.ptr<float>()[i]),"T16 CUDA accepted a zero model derivative");
    int checks=0;bool stopped=false;
    try {gpu.decode(input,PhaseParameters{8,20,.05,245,.2,.2,true},wrapped.ptr<float>(),candidate.ptr<float>(),
                    phase.ptr<float>(),optical.ptr<std::uint8_t>(),[&]{if(++checks>19)throw std::runtime_error("test stop");});}
    catch(const std::runtime_error& error){stopped=std::string(error.what())=="test stop";}
    require(stopped,"T16 CUDA did not check cancellation between image blocks");
    std::cout<<"T16 CUDA phase/evidence differential, analytic depth/ROI and cancellation tests passed."<<std::endl;
#else
    throw std::runtime_error("T16 CUDA self-test requires RECONSTRUCTION_ENABLE_CUDA");
#endif
}
} // namespace t16
