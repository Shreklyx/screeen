#!/usr/bin/env python3
"""Probe actual browser HEVC API and decode/draw an Annex B fixture with AUD NALs.
A successful run proves browser decoding, not calibrated HDR, physical AV sync or the app's network path.
"""
import argparse, base64, json, pathlib, re, shutil, threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from playwright.sync_api import sync_playwright
p=argparse.ArgumentParser();p.add_argument('--engine',choices=['chromium','firefox','webkit'],default='chromium');p.add_argument('--fixture',type=pathlib.Path);p.add_argument('--main10',action='store_true');p.add_argument('--require-playback',action='store_true');a=p.parse_args()
class Handler(BaseHTTPRequestHandler):
    def do_GET(self):
        self.send_response(200);self.send_header('Content-Type','text/html');self.end_headers();self.wfile.write(b'<html><title>Local codec probe</title><canvas id="screen" width="320" height="180"></canvas></html>')
server=ThreadingHTTPServer(('127.0.0.1',0),Handler)
threading.Thread(target=server.serve_forever,daemon=True).start()
try:
    with sync_playwright() as pw:
        launch={'args':['--no-sandbox']} if a.engine=='chromium' else {}
        if a.engine=='chromium' and shutil.which('chromium'): launch['executable_path']=shutil.which('chromium')
        b=getattr(pw,a.engine).launch(**launch);page=b.new_page();page.goto(f'http://127.0.0.1:{server.server_port}/')
        result=page.evaluate('''async () => {const result={secureContext:isSecureContext,decoder:typeof VideoDecoder==='function',encoder:typeof VideoEncoder==='function',profiles:[]};for(const codec of ['hev1.1.6.H186.B0','hev1.1.6.L153.B0','hev1.1.6.L120.B0','hev1.2.4.H186.B0','hev1.2.4.L153.B0','hev1.2.4.L120.B0']) {const row={codec};for(const [kind,api,config] of [['decode',globalThis.VideoDecoder,{codec,optimizeForLatency:true,hardwareAcceleration:'prefer-hardware'}],['encode',globalThis.VideoEncoder,{codec,width:1920,height:1080,framerate:60,bitrate:12000000,hardwareAcceleration:'prefer-hardware',latencyMode:'realtime',hevc:{format:'annexb'}}]]){try{row[kind]=!!api&&(await api.isConfigSupported(config)).supported}catch(e){row[kind]=false;row[kind+'Error']=String(e)}}result.profiles.push(row)}return result}''')
        result['browserVersion']=b.version;result['engine']=a.engine
        if a.fixture:
            raw=a.fixture.read_bytes(); starts=list(re.finditer(rb'\x00\x00\x00?\x01',raw)); aud=[m.start() for m in starts if m.end()<len(raw) and (raw[m.end()]>>1)&63==35]
            if not aud: raise ValueError('fixture must contain HEVC access unit delimiters (x265 aud=1)')
            boundaries=[0]+aud[1:]+[len(raw)]; units=[base64.b64encode(raw[i:j]).decode() for i,j in zip(boundaries,boundaries[1:])]
            codecs=[x['codec'] for x in result['profiles'] if x['decode'] and x['codec'].startswith('hev1.2.' if a.main10 else 'hev1.1.')]
            result['playback']={'status':'unsupported','inputUnits':len(units)}
            if codecs:
                result['playback']=page.evaluate('''async ({codec,units}) => {
                  let frames=0,drawn=0,error=null,colorSpace=null;const start=performance.now();const canvas=document.querySelector('#screen');const ctx=canvas.getContext('2d');
                  const decoder=new VideoDecoder({output(frame){frames++;try{colorSpace=frame.colorSpace.toJSON();ctx.drawImage(frame,0,0,canvas.width,canvas.height);drawn++}catch(e){error=String(e)}finally{frame.close()}},error(e){error=String(e)}});
                  try{decoder.configure({codec,optimizeForLatency:true,hardwareAcceleration:'prefer-hardware'});for(let i=0;i<units.length;i++){const data=Uint8Array.from(atob(units[i]),c=>c.charCodeAt(0));decoder.decode(new EncodedVideoChunk({type:i===0?'key':'delta',timestamp:Math.round(i*1e6/30),data}));}await decoder.flush()}catch(e){error=String(e)}finally{if(decoder.state!=='closed')decoder.close()}
                  return {status:!error&&frames===units.length&&drawn===frames?'passed':'failed',codec,inputUnits:units.length,frames,drawn,colorSpace,error,elapsedMs:performance.now()-start};
                }''',{'codec':codecs[0],'units':units})
        print(json.dumps(result,indent=2));b.close()
        if a.require_playback and result.get('playback',{}).get('status')!='passed': raise SystemExit(1)
        if result.get('playback',{}).get('status')=='failed': raise SystemExit(1)
finally:
    server.shutdown();server.server_close()
