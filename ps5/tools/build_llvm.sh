#!/bin/sh
# LLVM 21.1.8 (clang + lld) for the on-console builder, as this port's was built. Three builds under $PS5_LLVM:
#   host/      llvm-tblgen and clang-tblgen for the PC (the other two builds run them)
#   hostlibs/  clang and lld libraries for the PC: the builder's PC harness (ps5/builder/build_host.py)
#   ps5/       clang and lld libraries for the PS5 (zig clang from the Pit Stop kit): linked into the builder title
# The source gets Pit Stop's three LLVM patches (ps5/patches, from exploitizm/mkw-pit-stop tools/ps5): lld reading and
# writing files in memory, a big stack for clang's thread, an empty-base alignment fix for the PS5's C++ ABI.
# Needs cmake, ninja, clang, xz, curl. About an hour and 30 GB on 8 cores.
set -e
HERE=$(cd "$(dirname "$0")/.." && pwd)
eval "$(python3 "$HERE/paths.py" --sh)"
V=21.1.8
L=$PS5_LLVM
mkdir -p "$L" && cd "$L"
if [ ! -d src ]; then
    curl -L -o llvm.tar.xz "https://github.com/llvm/llvm-project/releases/download/llvmorg-$V/llvm-project-$V.src.tar.xz"
    mkdir src && tar xf llvm.tar.xz -C src --strip-components=1
    for p in "$HERE"/patches/ps5_llvm-*.patch; do patch -d src -p1 < "$p"; done
fi
COMMON="-G Ninja -DCMAKE_BUILD_TYPE=Release -DLLVM_TARGETS_TO_BUILD=X86 -DLLVM_INCLUDE_TESTS=OFF
        -DLLVM_INCLUDE_EXAMPLES=OFF -DLLVM_INCLUDE_BENCHMARKS=OFF"
LIBS_ONLY="-DLLVM_ENABLE_PROJECTS=clang;lld -DLLVM_BUILD_TOOLS=OFF -DCLANG_BUILD_TOOLS=OFF -DCLANG_ENABLE_ARCMT=OFF
           -DCLANG_ENABLE_STATIC_ANALYZER=OFF -DLLVM_ENABLE_ZLIB=OFF -DLLVM_ENABLE_ZSTD=OFF -DLLVM_ENABLE_LIBXML2=OFF
           -DLLVM_ENABLE_TERMINFO=OFF"
# the libraries the builder links (clang's cc1 and driver, lld's ELF port, and what they use), not every one
LIBS="lib/libLLVMAggressiveInstCombine.a lib/libLLVMAnalysis.a lib/libLLVMAsmParser.a lib/libLLVMAsmPrinter.a
      lib/libLLVMBinaryFormat.a lib/libLLVMBitReader.a lib/libLLVMBitWriter.a lib/libLLVMBitstreamReader.a
      lib/libLLVMCFGuard.a lib/libLLVMCGData.a lib/libLLVMCodeGen.a lib/libLLVMCodeGenTypes.a
      lib/libLLVMCore.a lib/libLLVMCoroutines.a lib/libLLVMCoverage.a lib/libLLVMDebugInfoBTF.a
      lib/libLLVMDebugInfoCodeView.a lib/libLLVMDebugInfoDWARF.a lib/libLLVMDebugInfoDWARFLowLevel.a
      lib/libLLVMDebugInfoGSYM.a lib/libLLVMDebugInfoMSF.a lib/libLLVMDebugInfoPDB.a lib/libLLVMDemangle.a
      lib/libLLVMExtensions.a lib/libLLVMFrontendAtomic.a lib/libLLVMFrontendDirective.a
      lib/libLLVMFrontendDriver.a lib/libLLVMFrontendHLSL.a lib/libLLVMFrontendOffloading.a
      lib/libLLVMFrontendOpenMP.a lib/libLLVMGlobalISel.a lib/libLLVMHipStdPar.a lib/libLLVMIRPrinter.a
      lib/libLLVMIRReader.a lib/libLLVMInstCombine.a lib/libLLVMInstrumentation.a lib/libLLVMLTO.a
      lib/libLLVMLinker.a lib/libLLVMMC.a lib/libLLVMMCDisassembler.a lib/libLLVMMCParser.a
      lib/libLLVMObjCARCOpts.a lib/libLLVMObject.a lib/libLLVMObjectYAML.a lib/libLLVMOption.a
      lib/libLLVMPasses.a lib/libLLVMProfileData.a lib/libLLVMRemarks.a lib/libLLVMSandboxIR.a
      lib/libLLVMScalarOpts.a lib/libLLVMSelectionDAG.a lib/libLLVMSupport.a lib/libLLVMSymbolize.a
      lib/libLLVMTarget.a lib/libLLVMTargetParser.a lib/libLLVMTextAPI.a lib/libLLVMTextAPIBinaryReader.a
      lib/libLLVMTransformUtils.a lib/libLLVMVectorize.a lib/libLLVMWindowsDriver.a lib/libLLVMX86AsmParser.a
      lib/libLLVMX86CodeGen.a lib/libLLVMX86Desc.a lib/libLLVMX86Disassembler.a lib/libLLVMX86Info.a
      lib/libLLVMipo.a lib/libclangAPINotes.a lib/libclangAST.a lib/libclangASTMatchers.a
      lib/libclangAnalysis.a lib/libclangBasic.a lib/libclangCodeGen.a lib/libclangDriver.a lib/libclangEdit.a
      lib/libclangExtractAPI.a lib/libclangFormat.a lib/libclangFrontend.a lib/libclangFrontendTool.a
      lib/libclangIndex.a lib/libclangInstallAPI.a lib/libclangLex.a lib/libclangParse.a lib/libclangRewrite.a
      lib/libclangRewriteFrontend.a lib/libclangSema.a lib/libclangSerialization.a lib/libclangSupport.a
      lib/libclangToolingCore.a lib/libclangToolingInclusions.a lib/liblldCommon.a lib/liblldELF.a"
libs() { ninja -C "$1" $LIBS; }

# 1. the table generators
[ -x host/bin/clang-tblgen ] || {
    cmake -S src/llvm -B host $COMMON -DLLVM_ENABLE_PROJECTS=clang -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++
    ninja -C host llvm-tblgen clang-tblgen
}
TBL="-DLLVM_TABLEGEN=$L/host/bin/llvm-tblgen -DCLANG_TABLEGEN=$L/host/bin/clang-tblgen -DLLVM_NATIVE_TOOL_DIR=$L/host/bin"

# 2. the PC libraries
cmake -S src/llvm -B hostlibs $COMMON $LIBS_ONLY $TBL -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++
libs hostlibs

# 3. the PS5 libraries: a FreeBSD cross build through zig clang with the kit's SDK headers and libc++
mkdir -p tc
Z="$PS5_KIT/zig"; B="$PS5_KIT/ps5-bundle"
FL="-target x86_64-sie-ps5 -march=znver2 -fPIC -nostdinc -D__PROSPERO__ -femulated-tls"
printf '#!/bin/sh\nexec "%s/zig" clang %s -isystem "%s/lib/include" -isystem "%s/sdk_include" "$@"\n' "$Z" "$FL" "$Z" "$B" > tc/ps5-cc
printf '#!/bin/sh\nexec "%s/zig" clang --driver-mode=g++ %s -nostdinc++ -isystem "%s/sdk_include/c++/v1" -isystem "%s/lib/include" -isystem "%s/sdk_include" "$@"\n' "$Z" "$FL" "$B" "$Z" "$B" > tc/ps5-c++
printf '#!/bin/sh\nexec "%s/zig" ar "$@"\n' "$Z" > tc/ps5-ar
printf '#!/bin/sh\nexec "%s/zig" ranlib "$@"\n' "$Z" > tc/ps5-ranlib
chmod +x tc/ps5-*
cat > tc/ps5.cmake <<CM
set(CMAKE_SYSTEM_NAME FreeBSD)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_C_COMPILER $L/tc/ps5-cc)
set(CMAKE_CXX_COMPILER $L/tc/ps5-c++)
set(CMAKE_AR $L/tc/ps5-ar)
set(CMAKE_RANLIB $L/tc/ps5-ranlib)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH /nonexistent)
CM
cmake -S src/llvm -B ps5 $COMMON $LIBS_ONLY $TBL -DCMAKE_TOOLCHAIN_FILE="$L/tc/ps5.cmake" \
    -DLLVM_HOST_TRIPLE=x86_64-sie-ps5 -DLLVM_DEFAULT_TARGET_TRIPLE=x86_64-unknown-freebsd -DLLVM_USE_HOST_TOOLS=ON \
    -DLLVM_ENABLE_BACKTRACES=OFF -DLLVM_ENABLE_CRASH_OVERRIDES=OFF -DLLVM_ENABLE_LIBEDIT=OFF -DLLVM_ENABLE_LIBPFM=OFF \
    -DHAVE_CXX_ATOMICS_WITHOUT_LIB=ON -DHAVE_CXX_ATOMICS64_WITHOUT_LIB=ON -DLLVM_HAS_ATOMICS=ON
libs ps5
echo "LLVM for the builder in $L (host/, hostlibs/, ps5/)"
