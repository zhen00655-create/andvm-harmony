#!/bin/sh
# Run on a Debian guest with the Node and npm under test on PATH.
set -eu
root=$(mktemp -d ./.harmosail-npm.XXXXXX)
root=$(realpath "$root")
trap 'rm -rf -- "$root"' EXIT
trap 'exit 1' HUP INT TERM
export npm_config_cache="$root/cache"
export npm_config_userconfig=/dev/null
export npm_config_audit=false npm_config_fund=false npm_config_offline=true
mkdir -p "$root/package" "$root/project"
printf '%s\n' '{"name":"hs-test-pkg","version":"1.0.0","main":"index.js"}' >"$root/package/package.json"
printf '%s\n' 'module.exports = 42;' >"$root/package/index.js"
tar -czf "$root/pkg.tgz" -C "$root" package
printf '%s\n' '{"name":"hs-test-app","version":"1.0.0","private":true,"dependencies":{"hs-test-pkg":"file:../pkg.tgz"}}' >"$root/project/package.json"
cd "$root/project"
measure() {
    label=$1
    shift
    start=$(date +%s%N)
    "$@"
    end=$(date +%s%N)
    echo "$label $(((end-start)/1000000)) ms"
}
measure node node -p 'process.version+" "+process.arch'
measure js node -e 'let v=0;for(let i=0;i<5000000;++i)v=(Math.imul(v,33)+i)|0;console.log(v)'
measure sha node -e 'const b=Buffer.alloc(16*1024*1024);for(const a of ["sha256","sha512"]) console.log(require("node:crypto").hash(a,b))'
measure npm npm --version
measure install npm install --offline --ignore-scripts --loglevel=error
node -e 'if(require("hs-test-pkg")!==42) process.exit(1); console.log("dependency=42")'
