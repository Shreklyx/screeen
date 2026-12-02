/* SLP1: independent BGRA8 pictures. No quality knobs, no lossy fallback. */
(function (root) {
  'use strict';
  const LIMIT = 64 * 1024 * 1024;
  function valid(w,h) { return Number.isInteger(w) && Number.isInteger(h) && w > 0 && h > 0 && w*h <= LIMIT/4; }
  function isFrame(a) { return a.length >= 4 && a[0]===83 && a[1]===76 && a[2]===80 && a[3]===49; }
  function encode(a,w,h) {
    if (!valid(w,h) || a.length!==w*h*4) throw Error('SLP1 dimensions');
    const out=new Uint8Array(a.length+13), view=new DataView(out.buffer);
    out.set([83,76,80,49]); view.setUint32(4,w,true);view.setUint32(8,h,true);out[12]=2;
    // Aligned BGRA buffers can compare four channels with one integer load.
    const words=a.byteOffset%4===0?new Uint32Array(a.buffer,a.byteOffset,a.length/4):null;
    const same=words?(p,q)=>words[p/4]===words[q/4]:(p,q)=>a[p]===a[q]&&a[p+1]===a[q+1]&&a[p+2]===a[q+2]&&a[p+3]===a[q+3];
    let i=13, row=w*4;
    for(let y=0;y<h;y++)for(let x=0;x<w;){
      let p=y*row+x*4,k=1,max=Math.min(64,w-x),kind=0;
      if(y&&same(p,p-row)){kind=2;while(k<max&&same(p+k*4,p+k*4-row))k++;}
      else if(max>=2&&same(p,p+4)){kind=1;while(k<max&&same(p,p+k*4))k++;}
      else while(k<max){let q=p+k*4;if((y&&same(q,q-row))||(x+k+1<w&&same(q,q+4)))break;k++;}
      let n=kind===2?0:kind===1?4:k*4;
      if(i+1+n>=out.length){out[12]=0;out.set(a,13);return out;}
      out[i++]=kind*64+k-1;out.set(a.subarray(p,p+n),i);i+=n;x+=k;
    }
    return out.subarray(0,i);
  }
  function decode(a){
    if(a.length<13||!isFrame(a))throw Error('SLP1 header');
    const v=new DataView(a.buffer,a.byteOffset,a.byteLength),w=v.getUint32(4,true),h=v.getUint32(8,true);
    if(!valid(w,h))throw Error('SLP1 dimensions');
    const bytes=w*h*4,row=w*4,mode=a[12];
    if(mode===0){if(a.length!==bytes+13)throw Error('SLP1 raw size');return {w,h,pixels:a.subarray(13)};}
    if((mode!==1&&mode!==2)||a.length-13>bytes||(mode===2&&a.length-13===bytes)||(mode===1&&(a.length-13)%5!==0))throw Error('SLP1 mode/size');
    const pixels=new Uint8Array(bytes);let i=13,p=0;
    while(i<a.length&&p<bytes){
      const token=a[i++], kind=mode===1?1:token>>6,k=(mode===1?token:(token&63)+1)*4;
      if(!k||k>bytes-p||(mode===2&&k>row-p%row))throw Error('SLP1 run');
      if(kind===0){if(i+k>a.length)throw Error('SLP1 literal');pixels.set(a.subarray(i,i+k),p);i+=k;}
      else if(kind===1){if(i+4>a.length)throw Error('SLP1 repeat');for(let j=0;j<k;j+=4)pixels.set(a.subarray(i,i+4),p+j);i+=4;}
      else if(kind===2){if(p<row)throw Error('SLP1 reference');pixels.copyWithin(p,p-row,p-row+k);}
      else throw Error('SLP1 token');p+=k;
    }
    if(p!==bytes||i!==a.length)throw Error('SLP1 incomplete');return {w,h,pixels};
  }
  root.SSPixelLossless={encode,decode,isFrame};
})(globalThis);
