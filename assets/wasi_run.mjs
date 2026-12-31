#!/usr/bin/env node
import { readFileSync } from "node:fs";
import { WASI } from "node:wasi";

const [wasmFile, ...args] = process.argv.slice(2);
if (!wasmFile) {
  console.error("usage: node wasi_run.mjs <module.wasm> [args...]");
  process.exit(2);
}

const wasi = new WASI({
  version: "preview1",
  args: [wasmFile, ...args],
  env: process.env,
  preopens: { ".": process.cwd() },
  returnOnExit: true,
});

const wasm = await WebAssembly.compile(readFileSync(wasmFile));
const instance = await WebAssembly.instantiate(wasm, wasi.getImportObject());
const code = wasi.start(instance);
process.exit(code ?? 0);
