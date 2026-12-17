# Replaying the independent Sculta geometry check

Use the [pinned development tree](https://github.com/wrong-nebula/sculta/tree/bdf85539a2b458ba50e2acd92ec8a15d3bbc048b).
Check that `git hash-object wasm/sculta.wasm` gives `ead438b824f0fc3e7c96ca3506a8477baa02ad43`.
Save the block below as `volume.cjs` outside HyperRoute and pass the pinned file as the sole
argument to `node volume.cjs`. The reference run used Node v26.15.0. No upstream JavaScript,
native executable or package install is required. The module receives no host imports.

The six draws per example set width, height, thickness, radius and two offsets. Every circle
lies inside its plate. Both ends of the cutting cylinder lie outside it. The comparison uses
the analytic circular volume even though the mesh approximates that circle with facets.
An export must pass every check. Read `failureCount` in the printed summary. `watertight`
counts only the paired-edge test. It is not a complete solid validity test.
The [record](sculta-evidence.json) labels this counter `pairedEdgeCases`. This exercise
does not run Sculta's native fuzz suite or its CI job.

```js
const fs=require('fs');
const bytes=fs.readFileSync(process.argv[2]);
const mod=new WebAssembly.Module(bytes);
if(WebAssembly.Module.imports(mod).length!==0) throw Error("unexpected imports");
function check(code,format){
  const w=new WebAssembly.Instance(mod,{}).exports;
  const id=w.sculta_session_new();
  function call(fn,arg,...rest) {
    const data=Buffer.from(arg),ptr=w.sculta_alloc(data.length);
    new Uint8Array(w.memory.buffer,ptr,data.length).set(data);
    fn(id,ptr,data.length,...rest);
    const result=Buffer.from(new Uint8Array(w.memory.buffer,w.sculta_result_ptr(),w.sculta_result_len()));
    const failed=w.sculta_result_is_err();
    w.sculta_dealloc(ptr,data.length);
    if(failed || result.length===0)throw Error("unexpected result "+arg+" "+result.toString().slice(0,200));
    return result;
  }
  try {
    call(w.sculta_session_eval,code,0,1);
    return call(w.sculta_session_export,format,0,0,64);
  } finally {w.sculta_session_free(id)}
}

let seed=163;
const next=(n)=>{seed=(1664525*seed+1013904223)>>>0;return seed%n};
const summary={attempts:0,matched:0,watertight:0,volumeWithinOnePercent:0,failureCount:0,examples:[],worst:0};
for(let k=0;k<512;k++){
  const x=(500+next(1601))/100, y=(500+next(1601))/100, z=(20+next(161))/100;
  const radius=(10+next(131))/100, dx=(next(161)-80)/100,dy=(next(161)-80)/100;
  const code="plate = box("+[x,y,z]+") | cut(cyl("+radius+", 4), at=[("+[dx,dy,0]+")])";
  try{
    summary.attempts++;
    const a=check(code,'stl'),b=check(code,'stl');
    if(!a.equals(b)) throw Error("bytes");
    ++summary.matched;
    const nf=a.readUInt32LE(80),edges=new Map();
    if(84+50*nf!==a.length || nf===0)throw Error("header");
    let v=0;
    for(let i=0;i<nf;i++){
      const points=Array.from({length:3},(_,j)=>[0,1,2].map(l=>a.readFloatLE(96+50*i+12*j+4*l)));
      if(!points.flat().every(Number.isFinite))throw Error("nonfinite");
      const [u,w,t]=points;
      v+=(u[0]*(w[1]*t[2]-w[2]*t[1])-u[1]*(w[0]*t[2]-w[2]*t[0])+u[2]*(w[0]*t[1]-w[1]*t[0]))/6;
      for(let j=0;j<3;j++){
        const m=points[j].join(","),n=points[(j+1)%3].join(",");
        if(m===n)throw Error("zero edge");
        const key=m<n?m+";"+n:n+";"+m;
        let e=edges.get(key)??[0,0];
        e[0]++;e[1]+=m<n?1:-1;edges.set(key,e);
      }
    }
    if([...edges.values()].some(([n,d])=>n!==2||d!==0))throw Error("unmatched edge");
    ++summary.watertight;
    const ref=(x*y-Math.PI*radius*radius)*z, err=Math.abs(Math.abs(v)/ref-1);
    summary.worst=Math.max(summary.worst,err);
    if(err>0.01)throw Error("volume");
    ++summary.volumeWithinOnePercent;
  }catch(e){summary.failureCount++;if(summary.examples.length<5)summary.examples.push({k,code,error:e.message})}
}
console.log(JSON.stringify(summary,null,2));
```
