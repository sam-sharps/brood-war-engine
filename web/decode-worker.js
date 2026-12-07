// Read the user's replay into this worker. The only request is for the decoder itself.
importScripts("wasm_exec.js");
self.onmessage = async ({data: file}) => {
  try {
    const go = new Go();
    const response = await fetch("decoder.wasm");
    if (!response.ok) throw new Error("The replay decoder is missing.");
    const {instance} = await WebAssembly.instantiate(await response.arrayBuffer(), go.importObject);
    go.run(instance).catch(error => self.postMessage({error: error.message}));
    const result = self.decodeBroodWarReplay(new Uint8Array(await file.arrayBuffer()));
    self.postMessage(result, result.bytes ? [result.bytes.buffer] : []);
  } catch (error) {
    self.postMessage({error: error.message});
  }
};
