# Item 641 diagnostic command record

Each block began in a fresh Bash process in `~/hr-npu-vitisai` unless specified.
Only diagnostic output excerpts are included. Home prefixes in output are
written as `$HOME`. The initial shell checked the workspace and created the
private directory as follows.

```bash
hostname; ls -ld ~/hr-npu-vitisai ~/hr-blitz ~/git; ls ~/hr-blitz; ls ~/git | head -60; df -h ~; id
mkdir -m700 ~/hr-npu-vitisai
```

```text
ls: cannot access '$HOME/hr-npu-vitisai': No such file or directory
```

These blocks document the investigation. Do not repeat the failed debug
experiment. The README gives the minimal recheck on this host. The XRT
archive and docs were fetched independently of Python provider resolution.

## Checkout inventory

```bash
for d in ~/hr-blitz/*/.git ~/git/*/.git; do echo "$d"; git -C "${d%/.git}" log -1 --format='%H %ci %s'; done
cd ~/hr-blitz/item-641
git remote
git rev-parse --is-shallow-repository
git branch -avv | head -15
git cat-file -t 9f5214c32466672582064fc78fe53c24151950f3
find ~/hr-blitz -type f -name hyperroute -executable | head -30
```

```text
fatal: git cat-file: could not get object info
```

## Remote fetch

```bash
cd ~/hr-blitz/item-641
git remote get-url origin | sed -E 's#(https?://)[^/]*@#\1#'
GIT_TERMINAL_PROMPT=0 GIT_SSH_COMMAND="ssh -o BatchMode=yes" timeout 20 git fetch --no-tags origin merge-train-27:refs/remotes/origin/merge-train-27
git branch -a --contains efb20ba9 | head
ls -la ~/hr-blitz/641-tools; ls -d *build*; ls -l .git; ls bench/sweeps | grep -Ei '641|npu'
```

```text
ls: cannot access '*build*': No such file or directory
```

## Worktree and prior build evidence

```bash
git -C ~/hr-blitz/item-641 worktree add -b t3/item-641-ub5-vitisai-npu --no-track ~/hr-blitz/item-641-ub5-vitisai origin/merge-train-27
cd ~/hr-blitz/item-641-ub5-vitisai
git rev-parse HEAD; git status --short; ls AGENTS.md; ls src/*npu*; cat ~/hr-blitz/641-tools/{verify.sh,live.json}; find $HOME -maxdepth 4 -name hyperroute -executable -type f 2>/dev/null | head -30
```

## Initial host audit

```bash
head -110 ~/hr-blitz/item-641-ub5-vitisai/AGENTS.md; ls /tmp/hr641-gcc/hyperroute; uname -a; cat /etc/os-release; lscpu | grep 'Model name'; lsmod | grep -iE 'amdxdna|xdna|xrt'; ls -l /dev/accel/* /sys/class/accel/*; ls /sys/class/accel/accel0/device/; lspci -nnk -s c8:00.1; modinfo amdxdna | head -18
dpkg-query -W '*xrt*' '*xdna*' '*onnxruntime*'; apt-cache search 'xrt|xdna' | grep -Ei 'xilinx|xdna|^xrt|^libxrt'; command -v xrt-smi; xrt-smi examine; ls /opt; ls /usr/bin/python*; python3 -V; python3 -c 'import onnxruntime as ort; print(ort.__version__,ort.get_available_providers())'; command -v uv; ls /tmp/hr641-gcc | head
```

```text
dpkg-query: no packages found matching *xrt*
dpkg-query: no packages found matching *xdna*
/usr/bin/bash: line 2: xrt-smi: command not found
ModuleNotFoundError: No module named 'onnxruntime'
```

## Firmware, package candidates, CLI and code inspection

```bash
date -u; cat /sys/class/accel/accel0/device/{vendor,device,revision,fw_version,vbnv}; cat /sys/module/amdxdna/srcversion; dpkg-query -W -f='${db:Status-Abbrev} ${Package} ${Version}\n' '*onnxruntime*' | grep '^ii'; dpkg -L libonnxruntime-providers | grep '\.so'; apt-cache show libxrt2 libxrt-npu2 libxrt-utils libxrt-utils-npu | grep -E '^(Package|Version|Depends|Filename|Homepage):'; /tmp/hr641-gcc/hyperroute --ai-npus | tee live.json; sha256sum /tmp/hr641-gcc/hyperroute
cd ~/hr-blitz/item-641-ub5-vitisai
git diff --stat efb20ba9 HEAD -- src/ai_npu.cpp include/kr/ai_npu.hpp src/ai_device_select.cpp; ls src/*device*; grep -nEi '641|ai-npus' STATUS.md docs/PLAN.md README.md | cut -c1-220 | head -16; grep -nE 'provider|xdna|runtime_unavailable' include/kr/ai_npu.hpp src/ai_npu.cpp src/ai_device_select.cpp | head -48; grep -nE 'paths|bench|sweep|home/' tools/check_local_paths.py
```

## Local Ubuntu package extraction

```bash
mkdir -p debs xrt docs tmp cache models
cd debs
apt-get --print-uris download libxrt2 libxrt-npu2 libxrt-utils libxrt-utils-npu libboost-filesystem1.90.0 libboost-program-options1.90.0
apt-get download libxrt2 libxrt-npu2 libxrt-utils libxrt-utils-npu libboost-filesystem1.90.0 libboost-program-options1.90.0 && for f in *.deb; do dpkg-deb -x "$f" ../xrt; done
find ../xrt -name '*smi*' -o -iname '*xdna*' -o -name '*.xclbin'
```

```text
'http://gb.archive.ubuntu.com/ubuntu/pool/main/b/boost1.90/libboost-filesystem1.90.0_1.90.0-6ubuntu1_amd64.deb'
'http://gb.archive.ubuntu.com/ubuntu/pool/main/b/boost1.90/libboost-program-options1.90.0_1.90.0-6ubuntu1_amd64.deb'
'http://gb.archive.ubuntu.com/ubuntu/pool/universe/x/xrt/libxrt-npu2_2.21.75%2bdfsg-4_amd64.deb'
'http://gb.archive.ubuntu.com/ubuntu/pool/universe/x/xrt/libxrt-utils_2.21.75%2bdfsg-4_amd64.deb'
'http://gb.archive.ubuntu.com/ubuntu/pool/universe/x/xrt/libxrt-utils-npu_2.21.75%2bdfsg-4_amd64.deb'
'http://gb.archive.ubuntu.com/ubuntu/pool/universe/x/xrt/libxrt2_2.21.75%2bdfsg-4_amd64.deb'
```

## First XRT examination

```bash
export XILINX_XRT="$PWD/xrt/usr" PATH="$PWD/xrt/usr/bin:$PATH" LD_LIBRARY_PATH="$PWD/xrt/usr/lib/x86_64-linux-gnu" TMPDIR="$PWD/tmp" XDG_CACHE_HOME="$PWD/cache"
file xrt/usr/bin/xrt-smi; ls xrt/usr/lib/x86_64-linux-gnu; xrt-smi examine; echo "examine=$?"; xrt-smi validate --help | head -60; ls -R xrt/usr/share/xrt | head -45; ls -l /usr/bin/python3; uv --version
```

```text
[xrt-smi] ERROR: mmap(addr=0x76133c000000, len=67108864, prot=3, flags=8209, offset=4362076160) failed (err=-11): Resource temporarily unavailable
[xrt-smi] ERROR: mmap(addr=0x771d28000000, len=67108864, prot=3, flags=8209, offset=4362076160) failed (err=-11): Resource temporarily unavailable
ls: cannot access 'xrt/usr/share/xrt': No such file or directory
```

## Memory limits and XRT validation

```bash
export XILINX_XRT="$PWD/xrt/usr" PATH="$PWD/xrt/usr/bin:$PATH" LD_LIBRARY_PATH="$PWD/xrt/usr/lib/x86_64-linux-gnu" TMPDIR="$PWD/tmp" XDG_CACHE_HOME="$PWD/cache"
ulimit -Sl; ulimit -Hl; grep -i locked /proc/self/limits; xrt-smi validate; echo "validate=$?"
strings "$LD_LIBRARY_PATH/libxrt_driver_xdna.so.2" | grep -iE 'heap|mlock|env|flags=|xdna_|\.ini' | grep -vE '^_|^Z' | head -90
find xrt/usr/lib/x86_64-linux-gnu/xrt -type f | head -50
cat /sys/class/accel/accel0/device/power_state; ls /dev/accel; cat /proc/meminfo | head -3; command -v strace
```

```text
[xrt-smi] ERROR: mmap(addr=0x7004f4000000, len=67108864, prot=3, flags=8209, offset=4362076160) failed (err=-11): Resource temporarily unavailable
```

## Public documentation and package indexes

```bash
cd docs
for name in latest 1.7.0 1.6.1 1.6.0 1.5.0 1.4.0; do
curl -sSL --max-time 25 -w '%{http_code} %{url_effective}\n' "https://ryzenai.docs.amd.com/en/$name/linux.html" -o "$name.html"; done
for target in 'app https://ryzenai.docs.amd.com/en/latest/app_development.html' 'install https://ryzenai.docs.amd.com/en/latest/inst.html' 'ep https://onnxruntime.ai/docs/execution-providers/Vitis-AI-ExecutionProvider.html' 'xdna https://raw.githubusercontent.com/amd/xdna-driver/main/README.md' 'releases https://api.github.com/repos/amd/xdna-driver/releases' 'ryzen https://api.github.com/repos/amd/RyzenAI-SW/releases' 'xrt https://api.github.com/repos/Xilinx/XRT/releases/latest'; do curl -sSL --max-time 25 -w '%{http_code} %{url_effective}\n' "${target#* }" -o "${target%% *}"; done
for pkg in onnxruntime-vitisai voe vaip amd-quark onnxruntime; do curl -sSL --max-time 25 -w '%{http_code} %{url_effective}\n' "https://pypi.org/pypi/$pkg/json" -o "$pkg.json"; done
```

```text
200 https://ryzenai.docs.amd.com/en/latest/linux.html
404 https://ryzenai.docs.amd.com/en/1.7.0/linux.html
200 https://ryzenai.docs.amd.com/en/1.6.1/linux.html
404 https://ryzenai.docs.amd.com/en/1.6.0/linux.html
404 https://ryzenai.docs.amd.com/en/1.5.0/linux.html
404 https://ryzenai.docs.amd.com/en/1.4.0/linux.html
200 https://ryzenai.docs.amd.com/en/latest/app_development.html
200 https://ryzenai.docs.amd.com/en/latest/inst.html
200 https://onnxruntime.ai/docs/execution-providers/Vitis-AI-ExecutionProvider.html
200 https://raw.githubusercontent.com/amd/xdna-driver/main/README.md
200 https://api.github.com/repos/amd/xdna-driver/releases
200 https://api.github.com/repos/amd/RyzenAI-SW/releases
200 https://api.github.com/repos/Xilinx/XRT/releases/latest
404 https://pypi.org/pypi/onnxruntime-vitisai/json
200 https://pypi.org/pypi/voe/json
200 https://pypi.org/pypi/vaip/json
200 https://pypi.org/pypi/amd-quark/json
200 https://pypi.org/pypi/onnxruntime/json
```

## Discarded heap setting probe

The debug option counted large pages. The address reservation failed and
the ini was moved out of the search path before any further XRT work.

```bash
export XILINX_XRT="$PWD/xrt/usr" PATH="$PWD/xrt/usr/bin:$PATH" LD_LIBRARY_PATH="$PWD/xrt/usr/lib/x86_64-linux-gnu" TMPDIR="$PWD/tmp" XDG_CACHE_HOME="$PWD/cache"
printf '[Debug]\nnum_heap_pages=1024\n' > xrt.ini
export XRT_INI_PATH=$PWD/xrt.ini
strace -o trace -e trace=openat,mmap xrt-smi examine; echo "rc=$?"; grep -E 'ini"|accel0"|MAP_LOCKED' trace | tail -12
grep -Ei 'xrt|Ubuntu|PHX|Phoenix|memlock|1502' docs/xdna | head -48; python3 -c "import bs4"; ls docs
```

```text
[xrt-smi] ERROR: mmap_range(len=68719476736) failed (err=-12): Cannot allocate memory
rc=1
ModuleNotFoundError: No module named 'bs4'
```

## Limits and HTML extracts

```bash
mv xrt.ini tmp/debug-probe.ini; systemctl --user show -p DefaultLimitMEMLOCK -p DefaultLimitMEMLOCKSoft; grep -A24 '### Q: How to allocate huge' docs/xdna; grep -E 'MAP_LOCKED|ENOMEM' trace | tail -4
cd docs
python3 - <<'PY'
import json,re,html,glob
for f in glob.glob('*.json'):
 d=json.load(open(f)).get('info',{})
 print(f, d.get('version'),d.get('summary'),d.get('home_page'))
for f in ('releases','ryzen','xrt'):
 d=json.load(open(f))
 for r in (d if isinstance(d,list) else [d])[:8]:
  print(r.get('tag_name'),[a['name'] for a in r.get('assets',[])][:12])
for f in ['latest.html','1.6.1.html','app','ep','install']:
 s=open(f).read()
 t=html.unescape(re.sub('<[^>]*>', ' ',s))
 t='\n'.join(' '.join(x.split()) for x in t.splitlines() if x.strip())
 open(f+'.txt','w').write(t)
 print(f); print('\n'.join(x[:360] for x in t.splitlines() if re.search('Strix|PHX|HPT|Phoenix|^Ryzen AI Software|Linux support|Ubuntu|VitisAIExecutionProvider|Linux installer|XDNA|onnxruntime-vitisai|7040|8040|BF16.*support',x,re.I))[:1600])
PY
grep -oE 'href="[^"]+"' latest.html | grep -Ei 'download|github|deb|\.sh|amd.com' | head -35
```

```text
mmap(NULL, 68786585600, PROT_READ|PROT_WRITE, MAP_PRIVATE|MAP_ANONYMOUS, -1, 0) = -1 ENOMEM (Cannot allocate memory)
```

## Distribution links and response headers

```bash
sed -n '36,145p' docs/latest.html.txt; sed -n '34,87p' docs/1.6.1.html.txt; grep -oE 'href="[^"]+"' docs/1.6.1.html | grep -Ei 'download|account|login|\.zip|\.tgz'
for url in $(grep -oE 'https://download.amd.com/[^"]+' docs/latest.html); do echo "$url"; curl -sSIL --max-time 20 "$url" | grep -iE 'HTTP/|^content-(length|type)|^location:' | cut -c1-138; done
cat docs/releases | head -c 200; ls -l /usr/bin/prlimit; grep -nE 'PHX|Linux|installation' docs/ep.txt | cut -c1-340 | head -14
```

```text
https://download.amd.com/js/analytics/analyticsinit.js
HTTP/1.1 200 OK
https://download.amd.com/opendownload/RyzenAI/1.9.0/RAI_1.9_Linux_NPU_XRT.zip
HTTP/1.1 200 OK
https://download.amd.com/opendownload/RyzenAI/1.9.0/ryzen_ai-1.9.0.tgz
HTTP/1.1 200 OK
https://download.amd.com/opendownload/RyzenAI/1.9.0/ryzen-ai-runtime_1.9.0-1_amd64.deb
HTTP/1.1 200 OK
https://download.amd.com/opendownload/RyzenAI/1.9.0/setup_ryzen_ai.sh
HTTP/1.1 200 OK
```

## AMD public XRT archive and installer terms

```bash
mkdir -p amd/{debs,root}
cd amd
base=https://download.amd.com/opendownload/RyzenAI/1.9.0
curl -fsSL --max-time 30 -O "$base/setup_ryzen_ai.sh"; grep -inE 'eula|accept|license' setup_ryzen_ai.sh | head -20
curl -fsSL --max-time 120 -O "$base/RAI_1.9_Linux_NPU_XRT.zip" && sha256sum *.zip && unzip -l *.zip | head -45
```

```text
074c981fad839ea4b7623337f63ed772e3469f5212d16c220b0f6f8b002b7877  RAI_1.9_Linux_NPU_XRT.zip
```

## Locked mapping trace and earlier guides

```bash
export XILINX_XRT="$PWD/xrt/usr" PATH="$PWD/xrt/usr/bin:$PATH" LD_LIBRARY_PATH="$PWD/xrt/usr/lib/x86_64-linux-gnu" TMPDIR="$PWD/tmp" XDG_CACHE_HOME="$PWD/cache"
strace -e trace=openat,mmap -o default.trace xrt-smi examine; echo "rc=$?"; grep -E 'MAP_LOCKED|/dev/accel' default.trace | tail -6
sudo -n -l /usr/bin/prlimit --pid $$ --memlock=268435456:268435456
cd docs; for rel in 1.7.1 1.8 1.8.0 1.7; do curl -sSL --max-time 15 -w '%{http_code} %{url_effective}\n' "https://ryzenai.docs.amd.com/en/$rel/linux.html" -o "$rel.html"; grep -E 'STX and KRK|Strix Point|current release supports' "$rel.html" | head -2; done
grep -Ei 'compil|deploy' app | grep 'href=' | head -5
```

```text
[xrt-smi] ERROR: mmap(addr=0x7e437c000000, len=67108864, prot=3, flags=8209, offset=4362076160) failed (err=-11): Resource temporarily unavailable
openat(AT_FDCWD, "/dev/accel/accel0", O_RDWR) = 3
mmap(0x7e437c000000, 67108864, PROT_READ|PROT_WRITE, MAP_SHARED|MAP_FIXED|MAP_LOCKED, 3, 0x104000000) = -1 EAGAIN (Resource temporarily unavailable)
200 https://ryzenai.docs.amd.com/en/1.7.1/linux.html
200 https://ryzenai.docs.amd.com/en/1.8/linux.html
404 https://ryzenai.docs.amd.com/en/1.8.0/linux.html
404 https://ryzenai.docs.amd.com/en/1.7/linux.html
```

## Ubuntu XRT with process-local limit

```bash
sudo -n /usr/bin/prlimit --pid $$ --memlock=268435456:268435456 || exit 1
ulimit -l
export XILINX_XRT="$PWD/xrt/usr" PATH="$PWD/xrt/usr/bin:$PATH" LD_LIBRARY_PATH="$PWD/xrt/usr/lib/x86_64-linux-gnu" TMPDIR="$PWD/tmp" XDG_CACHE_HOME="$PWD/cache"
xrt-smi examine 2>&1 | tee ubuntu-examine.log; echo "rc=${PIPESTATUS[0]}"
xrt-smi validate 2>&1 | tee ubuntu-validate.log; echo "rc=${PIPESTATUS[0]}"
```

```text
WARNING: User doesn't have admin permissions to set performance mode. Running validate in Default mode
XRT build version: 2.21.75
PID: 2215626
UID: 1000
[Tue Dec 29 15:53:40 2026 GMT]
HOST: ub-5
EXE: $HOME/hr-npu-vitisai/xrt/usr/bin/xrt-smi
[xrt-smi] ERROR: Archive not found: amdxdna/bins/xrt_smi_phx.a
Download manually from:
  https://raw.githubusercontent.com/Xilinx/VTD/2.21.75/archive/phx/xrt_smi_phx.a
And place it in: $HOME/.local/share/xrt/2.21.75/amdxdna/bins/xrt_smi_phx.a
rc=1
```

## Phoenix archive and model support

```bash
cd amd; unzip -qo *.zip -d debs
for f in debs/*.deb; do dpkg-deb -f "$f" Package Version Depends; dpkg-deb -I "$f" | grep 'preinst'; dpkg-deb -c "$f" | grep -Ei 'eula|xrt_smi_phx|xrt-smi$|libxrt_driver_xdna|/phx/' | head -16; done
cd ..
mkdir -p home/.local/share/xrt/2.21.75/amdxdna/bins
curl -fsSL --max-time 60 https://raw.githubusercontent.com/Xilinx/VTD/2.21.75/archive/phx/xrt_smi_phx.a -o home/.local/share/xrt/2.21.75/amdxdna/bins/xrt_smi_phx.a && file home/.local/share/xrt/2.21.75/amdxdna/bins/* && sha256sum home/.local/share/xrt/2.21.75/amdxdna/bins/*
curl -fsSL https://ryzenai.docs.amd.com/en/latest/modelrun.html -o docs/modelrun; grep -E 'PHX|HPT|only supported|BF16.*(STX|support)|vaip_config' docs/modelrun | sed 's/<[^>]*>/ /g' | head -26
```

```text
0970f2038ee7dcf33dbc704c2ac55271b94687b5a17181cdd2c9118ff195c508  home/.local/share/xrt/2.21.75/amdxdna/bins/xrt_smi_phx.a
```

## Ubuntu validation and AMD userspace extraction

```bash
sudo -n /usr/bin/prlimit --pid $$ --memlock=268435456:268435456 || exit 1
ulimit -l
export XILINX_XRT="$PWD/xrt/usr" PATH="$PWD/xrt/usr/bin:$PATH" LD_LIBRARY_PATH="$PWD/xrt/usr/lib/x86_64-linux-gnu" TMPDIR="$PWD/tmp" XDG_CACHE_HOME="$PWD/cache"
export HOME="$PWD/home" XDG_DATA_HOME="$PWD/home/.local/share"
xrt-smi validate 2>&1 | tee ubuntu-validate2.log; echo "rc=${PIPESTATUS[0]}"
cd amd; for f in debs/*-base.deb debs/*-npu.deb debs/xrt_plugin*.deb; do dpkg-deb -x "$f" root; done
cd root/opt/xilinx/xrt; LD_LIBRARY_PATH="$PWD/lib" ldd bin/unwrapped/xrt-smi | grep 'not found'; cat bin/xrt-smi | tail -30; ls /usr/lib/x86_64-linux-gnu/libboost*1.83* | head -10; ls /usr/share/keyrings/ubuntu-archive-keyring.gpg
```

```text
WARNING: User doesn't have admin permissions to set performance mode. Running validate in Default mode
	libboost_filesystem.so.1.83.0 => not found
	libboost_program_options.so.1.83.0 => not found
ls: cannot access '/usr/lib/x86_64-linux-gnu/libboost*1.83*': No such file or directory
```

## Authenticated Ubuntu archive metadata and local Boost libraries

```bash
set -e
cd amd
repo=https://archive.ubuntu.com/ubuntu
curl -fsSL "$repo/dists/noble/InRelease" -o InRelease
gpgv --keyring /usr/share/keyrings/ubuntu-archive-keyring.gpg InRelease
curl -fsSL "$repo/dists/noble/main/binary-amd64/Packages.xz" -o Packages.xz
awk 'length($1)==64 && $3=="main/binary-amd64/Packages.xz"{print $1," Packages.xz"}' InRelease | sha256sum -c -
xzcat Packages.xz | awk -v RS='' '/^Package: libboost-(filesystem|program-options)1.83.0\n/' > boost
grep -E '^(Version|Filename|SHA256):' boost
while read -r name hash; do curl -fsSL "$repo/$name" -o "debs/${name##*/}"; echo "$hash  debs/${name##*/}" | sha256sum -c -; dpkg-deb -x "debs/${name##*/}" root; done < <(awk '/^Filename:/{f=$2}/^SHA256:/{print f,$2}' boost)
```

## AMD XRT and second CLI capture

```bash
sudo -n /usr/bin/prlimit --pid $$ --memlock=268435456:268435456 || exit 1
ulimit -l
export XILINX_XRT="$PWD/amd/root/opt/xilinx/xrt" HOME="$PWD/home" TMPDIR="$PWD/tmp" XDG_CACHE_HOME="$PWD/cache" XDG_DATA_HOME="$PWD/home/.local/share"
export PATH="$XILINX_XRT/bin/unwrapped:$PATH" LD_LIBRARY_PATH="$XILINX_XRT/lib:$PWD/amd/root/usr/lib/x86_64-linux-gnu"
xrt-smi examine 2>&1 | tee amd-examine.log; echo "rc=${PIPESTATUS[0]}"
xrt-smi validate > amd-validate.log 2>&1; echo "rc=$?"; tr '\r' '\n' < amd-validate.log | grep -vE 'Running Test|^.{0,12} +$' | tail -30
xrt-smi examine -r platform | head -45
/tmp/hr641-gcc/hyperroute --ai-npus | tee live-after.json; cmp live.json live-after.json
```

## Library inventory and device requirements

```bash
grep -iE 'onnxruntime|voe|quark|vaip_config|VitisAI' docs/latest.html.txt amd/setup_ryzen_ai.sh | cut -c1-210 | head -50; grep -iE 'PHX|HPT|xclbin|X1 |config_file' docs/modelrun | sed -E 's/<[^>]*>/ /g;s/ +/ /g' | head -32; cat docs/onnxruntime-vitisai.json; python3 - <<'PY'
import json
for name in ['onnxruntime','voe','amd-quark']:
 d=json.load(open('docs/'+name+'.json'))
 print(name, [x['filename'] for x in d['urls'] if ('linux' in x['filename'] and 'x86_64' in x['filename'] or 'any.whl' in x['filename'])][:14])
PY
ls -d /opt/*xrt* /opt/*ryzen*; ls -d /usr/local/lib/python*; find /usr/lib /usr/local/lib /opt -iname 'vaip_config.json' -o -name '*vitisai*.so*' -o -iname 'libvaip*'; grep -n -i -e 'vitis' -e 'Ryzen' docs/ep.txt | cut -c1-350 | head -12; ls -l /tmp/hr641-gcc/hyperroute; grep '^CMAKE_HOME_DIRECTORY' /tmp/hr641-gcc/CMakeCache.txt; ulimit -l
```

```text
ls: cannot access '/opt/*xrt*': No such file or directory
ls: cannot access '/opt/*ryzen*': No such file or directory
```

## Provider resolution and stock ORT control

```bash
export UV_CACHE_DIR="$PWD/cache/uv" UV_PYTHON_INSTALL_DIR="$PWD/python" UV_PYTHON_BIN_DIR="$PWD/bin" TMPDIR="$PWD/tmp" XDG_CACHE_HOME="$PWD/cache" UV_NO_CONFIG=1 UV_NO_PROGRESS=1
uv venv --python 3.12 --managed-python venv && venv/bin/python -V
uv pip install --python venv/bin/python --index-url https://pypi.org/simple --only-binary :all: onnxruntime-vitisai; echo "rc=$?"
uv pip install --python venv/bin/python --index-url https://pypi.org/simple --only-binary :all: onnxruntime==1.32.0 && venv/bin/python -c 'import onnxruntime as ort; print(ort.__version__,ort.get_available_providers()); import onnxruntime.quantization'
```

```text
Downloading cpython-3.12.14-linux-x86_64-gnu (download) (32.6MiB)
 Downloaded cpython-3.12.14-linux-x86_64-gnu (download)
Using CPython 3.12.14
Creating virtual environment at: venv
Activate with: source venv/bin/activate
Python 3.12.14
Using Python 3.12.14 environment at: venv
  × No solution found when resolving dependencies:
  ╰─▶ Because there are no versions of onnxruntime-vitisai and you require
      onnxruntime-vitisai, we can conclude that your requirements are
      unsatisfiable.
rc=1
Using Python 3.12.14 environment at: venv
Resolved 5 packages in 283ms
Downloading numpy (15.6MiB)
Downloading onnxruntime (26.5MiB)
 Downloaded numpy
 Downloaded onnxruntime
Prepared 5 packages in 522ms
Installed 5 packages in 11ms
 + flatbuffers==26.12.11
 + numpy==2.6.0
 + onnxruntime==1.32.0
 + packaging==26.4
 + protobuf==7.37.1
Traceback (most recent call last):
  File "<string>", line 1, in <module>
  File "$HOME/hr-npu-vitisai/venv/lib/python3.12/site-packages/onnxruntime/quantization/__init__.py", line 1, in <module>
    from .calibrate import (  # noqa: F401
  File "$HOME/hr-npu-vitisai/venv/lib/python3.12/site-packages/onnxruntime/quantization/calibrate.py", line 20, in <module>
    import onnx
ModuleNotFoundError: No module named 'onnx'
1.32.0 ['AzureExecutionProvider', 'CPUExecutionProvider']
```

## Quantization import and release notes

```bash
export UV_CACHE_DIR="$PWD/cache/uv" UV_PYTHON_INSTALL_DIR="$PWD/python" UV_PYTHON_BIN_DIR="$PWD/bin" TMPDIR="$PWD/tmp" XDG_CACHE_HOME="$PWD/cache" UV_NO_CONFIG=1 UV_NO_PROGRESS=1
uv pip install --python venv/bin/python --index-url https://pypi.org/simple --only-binary :all: onnx && venv/bin/python -c 'import onnxruntime as ort, onnx, onnxruntime.quantization; print(ort.__version__,ort.get_available_providers(),onnx.__version__)'
curl -sSL --max-time 20 -w '%{http_code} %{url_effective}\n' https://ryzenai.docs.amd.com/en/latest/relnotes.html -o docs/relnotes
grep -iE 'linux|PHX|HPT|Phoenix|7040|8040|Vitis AI EP|ONNX Runtime' docs/relnotes | sed -E 's/<[^>]*>/ /g;s/ +/ /g' | head -36
grep -n -A5 'When compiling INT8 models on PHX' docs/modelrun | sed 's/<[^>]*>/ /g'
cd ~/hr-blitz/item-641-ub5-vitisai; grep -nEi 'item 641\.|641\. Discover' docs/PLAN.md | tail -3; head -45 tools/check_local_paths.py; ls bench/sweeps | grep -i '641\|npu'; ls tools | grep -Ei 'npu|onnx'
```

```text
Using Python 3.12.14 environment at: venv
Resolved 4 packages in 220ms
Downloading onnx (4.0MiB)
 Downloaded onnx
Prepared 2 packages in 97ms
Installed 2 packages in 12ms
 + ml-dtypes==0.7.0
 + onnx==1.24.0
1.32.0 ['AzureExecutionProvider', 'CPUExecutionProvider'] 1.24.0
200 https://ryzenai.docs.amd.com/en/latest/relnotes.html
```

## License terms and source hashes

```bash
sed -n '25286,25325p' ~/hr-blitz/item-641-ub5-vitisai/docs/PLAN.md; sed -n '105,120p' amd/setup_ryzen_ai.sh; grep -oE 'href="[^"]*"' docs/1.7.1.html | grep -E 'account|opendownload'; sha256sum docs/{latest.html,1.6.1.html,1.7.1.html,1.8.html,app,modelrun,xdna} amd/setup_ryzen_ai.sh; grep -E '^Test |Test Status|Power Mode|^Validation|^WARNING' amd-validate.log; grep -i 'vitisai' docs/ep.txt | cut -c1-100 | head -2; ls -la ~/hr-blitz/item-641-ub5-vitisai/bench/sweeps | head -6
```

```text
5e06b009d095d8c5b2254bb9c62a073250d7b7dd8d2984ba354fc9f74cb6c30a  docs/latest.html
dbd97575428dfc051a2d63ca3297c3c0846dc8211e25e2d7e8e594066ebcac14  docs/1.6.1.html
824bfae99ddfb3df689f17b9053a2b5ef487e62c7968d0ac14e38d34ab617e5c  docs/1.7.1.html
1d9ccc32f29c4622f21ee4d1d27648e101c56dfbd46b8767f913a1d33d058fd7  docs/1.8.html
6a55603d57ba8a63c955db6b7c64aae26fb9d421274bcf1fae23b4a276eef0ca  docs/app
152e2094c2cf505fdd86d3439a4924e592945dbecf178d51ecda478f0b6b2eb9  docs/modelrun
87565ad20ca0034bc4d82e072bfefe403d08c63234ebb079a48e13308045dd7c  docs/xdna
6450a380ea6223745cb04814adfcf4cb05bb8914a4c9c073cabb9ca8bbb710d5  amd/setup_ryzen_ai.sh
WARNING: User doesn't have admin permissions to set performance mode. Running validate in default mode
```

## AMD XRT JSON schema and URLs

```bash
sudo -n /usr/bin/prlimit --pid $$ --memlock=268435456:268435456 || exit 1
ulimit -l
export XILINX_XRT="$PWD/amd/root/opt/xilinx/xrt" HOME="$PWD/home" TMPDIR="$PWD/tmp" XDG_CACHE_HOME="$PWD/cache" XDG_DATA_HOME="$PWD/home/.local/share"
export PATH="$XILINX_XRT/bin/unwrapped:$PATH" LD_LIBRARY_PATH="$XILINX_XRT/lib:$PWD/amd/root/usr/lib/x86_64-linux-gnu"
xrt-smi validate --help | head -65; xrt-smi examine -f JSON -o amd-examine.json; head -80 amd-examine.json
venv/bin/python -c 'import onnxruntime as ort; print(ort.__version__,ort.get_available_providers())'
grep -iE 'xrt|amdxdna' /proc/modules; stat -c '%A %U %G %t:%T %n' /dev/accel/accel0
for url in https://ryzenai.docs.amd.com/en/1.9.0/linux.html https://ryzenai.docs.amd.com/en/1.9/linux.html https://ryzenai.docs.amd.com/en/latest/licenses.html https://pypi.org/pypi/onnxruntime-providers-ryzenai/json; do curl -sSL --max-time 20 -w '%{http_code} %{url_effective}\n' "$url" -o /dev/null; done
```

```text
404 https://ryzenai.docs.amd.com/en/1.9.0/linux.html
200 https://app.readthedocs.com/accounts/login/ (redirect from /en/1.9/linux.html, stopped at login)
200 https://ryzenai.docs.amd.com/en/latest/licenses.html
404 https://pypi.org/pypi/onnxruntime-providers-ryzenai/json
```

## Explicit PCI target

```bash
sudo -n /usr/bin/prlimit --pid $$ --memlock=268435456:268435456 || exit 1
ulimit -l
export XILINX_XRT="$PWD/amd/root/opt/xilinx/xrt" HOME="$PWD/home" TMPDIR="$PWD/tmp" XDG_CACHE_HOME="$PWD/cache" XDG_DATA_HOME="$PWD/home/.local/share"
export PATH="$XILINX_XRT/bin/unwrapped:$PATH" LD_LIBRARY_PATH="$XILINX_XRT/lib:$PWD/amd/root/usr/lib/x86_64-linux-gnu"
xrt-smi validate --batch -d 0000:c8:00.1 -f JSON -o amd-validate.json >amd-batch.log 2>&1; echo "validate=$?"; head -65 amd-validate.json
cd amd/root/opt/xilinx/xrt; ls -l lib/libxrt_driver_xdna*; grep -iE 'X1|Phoenix|XDNA' ../../../../setup_ryzen_ai.sh | head
```

## Device and package fingerprints

```bash
mkdir -p ~/hr-blitz/item-641-ub5-vitisai/bench/sweeps/2026-12-29_item641-ub5-vitisai-npu
cat /sys/class/accel/accel0/device/uevent | head -9; grep -E '^XRT|^  Version|^  amdxdna|^  NPU|^\|\[' ubuntu-examine.log; sha256sum amd/debs/*.deb debs/*.deb; cat /proc/sys/kernel/osrelease; ls -l /sys/class/accel/accel0/device/driver; cat /etc/os-release | head -4; lsmod | grep -iE 'amdxdna|xdna|xrt'
```

```text
d36329139070037ce08aad7f12ecbf6ad14ae764b5dd824915fdc7e319205369  amd/debs/libboost-filesystem1.83.0_1.83.0-2.1ubuntu3_amd64.deb
a72f5c27dc06d7cc5fffbbd818d71dec4316871adb1815394d716fd17c150088  amd/debs/libboost-program-options1.83.0_1.83.0-2.1ubuntu3_amd64.deb
e1fb2db48da4fb7e1f36099d6a6d80309676fa748241e7d2c25f2ce6625d1657  amd/debs/xrt_202620.2.26.89_24.04-amd64-base-dev.deb
db408637ec8551562d97128944a286f37ba3ba4b5bf0f24fe2490f8d0f352c26  amd/debs/xrt_202620.2.26.89_24.04-amd64-base.deb
d926139b123af62e11b622598fe238830180831aeccd9af5b22ea890cca4d293  amd/debs/xrt_202620.2.26.89_24.04-amd64-npu.deb
53bfd4af282a905eb1f8ee099724dcb130bb5b727255d5ec24429f63109c0f51  amd/debs/xrt_plugin.2.26.260102.59.release_24.04-amd64-amdxdna.deb
3f78b71bf3bcaf465ee3010a7fd09e0374a1e3be040b4520a71466788f1fa93b  debs/libboost-filesystem1.90.0_1.90.0-6ubuntu1_amd64.deb
552699d9211d5e9bc6c2ff97c412a901b431ba61eb7d93c8c139c3d20f45104e  debs/libboost-program-options1.90.0_1.90.0-6ubuntu1_amd64.deb
6c641f0646b5098c9131771b8de82fe5c7a5c27b2bfa7cd4ae0b2a867d418083  debs/libxrt-npu2_1%3a2.21.75+dfsg-4_amd64.deb
2693b7ec14a70da7bf6d99056a64235598f9efc9b6464dcbee0f2a21e5ea4c2a  debs/libxrt-utils-npu_1%3a2.21.75+dfsg-4_amd64.deb
5e6da3eb49e2a3510b8a7fc96c3c849fcccc7e3b94f4a636a8416453dbadef0e  debs/libxrt-utils_1%3a2.21.75+dfsg-4_amd64.deb
34657125da1d716883ea6d1ed9755db3f61ced1664fbc682f7749cc3169f35af  debs/libxrt2_1%3a2.21.75+dfsg-4_amd64.deb
```

## Live observation for results.json

```bash
export SWEEP=~/hr-blitz/item-641-ub5-vitisai/bench/sweeps/2026-12-29_item641-ub5-vitisai-npu
sudo -n /usr/bin/prlimit --pid $$ --memlock=268435456:268435456 || exit 1
ulimit -l
export XILINX_XRT="$PWD/amd/root/opt/xilinx/xrt" HOME="$PWD/home" TMPDIR="$PWD/tmp" XDG_CACHE_HOME="$PWD/cache" XDG_DATA_HOME="$PWD/home/.local/share"
export PATH="$XILINX_XRT/bin/unwrapped:$PATH" LD_LIBRARY_PATH="$XILINX_XRT/lib:$PWD/amd/root/usr/lib/x86_64-linux-gnu"
PYTHONPATH="$SWEEP" venv/bin/python -B - <<'PY'
import json,verify
from pathlib import Path
obs=verify.observe('/tmp/hr641-gcc/hyperroute')
assert obs['hyperroute']==json.loads(Path('live.json').read_text())
Path('observed.json').write_text(json.dumps(obs,indent=2)+'\n')
print(json.dumps(obs,indent=2))
PY
```

## Live recheck

```bash
export SWEEP=~/hr-blitz/item-641-ub5-vitisai/bench/sweeps/2026-12-29_item641-ub5-vitisai-npu
sudo -n /usr/bin/prlimit --pid $$ --memlock=268435456:268435456 || exit 1
ulimit -l
export XILINX_XRT="$PWD/amd/root/opt/xilinx/xrt" HOME="$PWD/home" TMPDIR="$PWD/tmp" XDG_CACHE_HOME="$PWD/cache" XDG_DATA_HOME="$PWD/home/.local/share"
export PATH="$XILINX_XRT/bin/unwrapped:$PATH" LD_LIBRARY_PATH="$XILINX_XRT/lib:$PWD/amd/root/usr/lib/x86_64-linux-gnu"
venv/bin/python -B "$SWEEP/verify.py" --live /tmp/hr641-gcc/hyperroute > live-verify.log
rc=$?; tail -1 live-verify.log; echo "live=$rc"; test "$rc" -eq 2
```

```text
Blocked: VitisAIExecutionProvider absent. No inference attempted.
live=2
```

## Offline checks and negative tests

```bash
export SWEEP=~/hr-blitz/item-641-ub5-vitisai/bench/sweeps/2026-12-29_item641-ub5-vitisai-npu
python3 -B "$SWEEP/verify.py"
PYTHONPATH="$SWEEP" python3 -B - <<'PY'
from copy import deepcopy
from pathlib import Path
import json,verify
data=json.loads(Path(verify.__file__).with_name("results.json").read_text())
for path,value in [(("observation","xrt","tests","latency"),"FAILED"),(("observation","hyperroute","npus",0,"qualified"),True),(("tier2","zero_cpu_fallback_proven"),True),(("observation","firmware"),""),(("observation","available_providers"),[])]:
 test=deepcopy(data)
 node=test
 for key in path[:-1]: node=node[key]
 node[path[-1]]=value
 try: verify.verify(test)
 except ValueError as e: print("rejected",path,str(e))
 else: raise SystemExit("invalid observation accepted")
PY
ls -l "$SWEEP"; ulimit -l; git -C "$SWEEP" status --short
```

```text
Recorded evidence consistent. Tier 2 remains unqualified.
rejected ('observation', 'xrt', 'tests', 'latency') XRT validation incomplete
rejected ('observation', 'hyperroute', 'npus', 0, 'qualified') unexpected HyperRoute discovery or qualification
rejected ('tier2', 'zero_cpu_fallback_proven') unexpected inference claim
rejected ('observation', 'firmware') firmware mismatch
rejected ('observation', 'available_providers') provider list changed, reassess support before inference
```

## README recheck

The documented command also returned 2 when run from the sweep directory.

```bash
set +e
sed -n '/^```bash$/,/^```$/p' README.md | sed '1d;$d' | bash > ~/hr-npu-vitisai/readme-live.log
rc=$?; tail -1 ~/hr-npu-vitisai/readme-live.log; echo "live=$rc"; test "$rc" -eq 2
```

## Repository checks and incremental bundle

Run from the worktree root. The bundle requires the listed base commit.

```bash
sweep=bench/sweeps/2026-12-29_item641-ub5-vitisai-npu
git add -- "$sweep/README.md" "$sweep/results.json" "$sweep/verify.py" "$sweep/commands.md"
python3 tests/python/test_briefs.py
python3 tools/check_local_paths.py
python3 tools/check_version.py --sources
git diff --check
git diff --cached --check
git diff --cached --stat
git status --short
git ls-files --eol "$sweep"
git -c user.name="Lee Farrand" -c user.email=lee@leefarrand.com commit -m "Record XDNA 1 validation and the Linux Vitis AI blocker on ub-5 (item 641)"
git show -s --format='%H %P %an <%ae> %s'
git diff --check HEAD^ HEAD
git bundle create item641-ub5-vitisai.bundle 9f5214c32466672582064fc78fe53c24151950f3..t3/item-641-ub5-vitisai-npu
git bundle verify item641-ub5-vitisai.bundle
git bundle list-heads item641-ub5-vitisai.bundle
sha256sum item641-ub5-vitisai.bundle
git status --short
```
