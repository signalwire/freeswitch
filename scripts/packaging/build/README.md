# Building FreeSWITCH packages using `FSDEB`
## Install build dependencies first
In order to build FreeSWITCH packages first you need to install build dependencies. There are two ways:
* [Compile the build dependencies](#manually-compile-build-dependencies) - for Open Source FreeSWITCH
* [From the FreeSWITCH Enterprise Debian repository](#install-build-dependencies-from-repo) - for FreeSWITCH Enterprise customers

<a name="manually-compile-build-dependencies"></a>
### Compile the build dependencies
From a checkout of the `master` branch, build all the dependencies and register them as a local APT repository:
```bash
scripts/packaging/build/dependencies/build-dependencies.sh --setup --all --repo --clone --git-https
```
See the [Dependency Building Guide](dependencies/README.md) for the other options and for building a single library.

<a name="install-build-dependencies-from-repo"></a>
### Install the build dependencies from the FreeSWITCH Enterprise repository
FreeSWITCH Enterprise customers can configure the Enterprise Debian repository with [FSGET](/scripts/packaging), using the `API Token` issued with their subscription:
```bash
curl -sSL https://freeswitch.org/fsget | bash -s <API token>
```
Configuring the repo is enough. Dependencies will be installed during the FreeSWITCH building process.

> Note: There is a possibility to use pre-created [Dockerfile(s)](/docker/build) for building images, see comments inside each Dockerfile.

---
## Prerequisites
FreeSWITCH packages can be built when FreeSWITCH is cloned using `git` only.
(Methods described here won't work if you download a source tarball and extract it)

Please make sure you have `git` and `curl` installed:
```bash
apt-get update
apt-get install -y git curl
```

## Cloning FreeSWITCH
Assuming you build Debian packages for a FreeSWITCH release (this can be your fork or another branch as well).

```bash
cd /usr/src
git clone https://github.com/signalwire/freeswitch -b v1.11
```

---
## Building packages with `FSDEB`
```bash
curl -sSL https://freeswitch.org/fsdeb | bash -s -- -b 999 -o /usr/src/fsdebs/ -w /usr/src/freeswitch
```
That's pretty much it!

## Output
`FSDEB` will generate `.deb`, `.dsc`, `.changes`, and `.tar.*` files in the output directory:
```bash
ls -la /usr/src/fsdebs/
```

## Usage
You may be interested in other arguments of `FSDEB`:
```bash
curl -sSL https://freeswitch.org/fsdeb | bash -s -- -b BUILD_NUMBER -o OUTPUT_DIR [-w WORKING_DIR]
```

Required:
- `-b`: Build number (part of package version)
- `-o`: Output directory for packages

Optional:
- `-w`: Working directory (defaults to git root, needs to be git tree)
