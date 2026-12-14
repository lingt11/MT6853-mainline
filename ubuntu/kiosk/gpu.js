const port=process.argv[2]||9222;
(async()=>{const v=await (await fetch('http://127.0.0.1:'+port+'/json/version')).json();const ws=new WebSocket(v.webSocketDebuggerUrl);
ws.onopen=()=>ws.send(JSON.stringify({id:1,method:'SystemInfo.getInfo'}));
ws.onmessage=e=>{let g=JSON.parse(e.data).result.gpu;console.log(g.auxAttributes.glRenderer,g.auxAttributes.glImplementationParts,g.featureStatus.gpu_compositing,g.featureStatus.rasterization,g.featureStatus.webgl);ws.close()}})()
