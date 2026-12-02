import test from 'node:test';
import assert from 'node:assert/strict';
import '../public/pixel-lossless.js';
const codec=globalThis.SSPixelLossless;
for(const type of ['flat','random','rows']) test(`SLP1 ${type} exact BGRA`,()=>{
 const w=257,h=33,a=new Uint8Array(w*h*4);let r=42;
 for(let i=0;i<a.length;i++){r=(Math.imul(r,1664525)+1013904223)>>>0;a[i]=type==='flat'?42:type==='rows'?((i%(w*4))*7)&255:r>>>24;}
 const encoded=codec.encode(a,w,h), result=codec.decode(encoded);
 assert.equal(result.w,w);assert.equal(result.h,h);assert.deepEqual(result.pixels,a);
 assert.equal(encoded[12],type==='random'?0:2);
 assert.throws(()=>codec.decode(encoded.subarray(0,encoded.length-1)));
});
test('SLP1 dimensions and header validation',()=>{assert.throws(()=>codec.encode(new Uint8Array(0),8192,8192));assert.throws(()=>codec.decode(new Uint8Array(13)));});

const golden=Uint8Array.of(83,76,80,49,65,0,0,0,2,0,0,0,2,127,7,7,7,7,0,7,7,7,7,191,128);
test('SLP1 C++/JS golden wire fixture, aligned and unaligned',()=>{
 const raw=new Uint8Array(521).fill(7);
 for(const a of [raw.subarray(0,520),raw.subarray(1)]){
   assert.deepEqual(codec.encode(a,65,2),golden);
   assert.deepEqual(codec.decode(golden).pixels,a);
 }
});
test('SLP1 rejects every truncated golden fixture and invalid tokens',()=>{
 for(let n=0;n<golden.length;n++)assert.throws(()=>codec.decode(golden.subarray(0,n)));
 for(const [offset,value] of [[13,128],[13,192],[24,129]]){
   const b=golden.slice();b[offset]=value;assert.throws(()=>codec.decode(b));
 }
});
test('SLP1 rejects noncanonical mode sizes',()=>{
 const b=Uint8Array.of(83,76,80,49,1,0,0,0,1,0,0,0,2,0,0,0,0);
 assert.throws(()=>codec.decode(b));
 b[12]=1;assert.throws(()=>codec.decode(b));
});
