# Build settings (sourced, not run). Everything heavy lives under $ORCA_AR_HOME on the Linux filesystem, not in this checkout.
AR_REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
export ORCA_AR_HOME=${ORCA_AR_HOME:-$HOME/orca-ar}
AR_TOOLS=$ORCA_AR_HOME/toolchain
AR_ENGINE=$ORCA_AR_HOME/engine                                 # working copy of orcaslicer-android, our patches applied
AR_ENGINE_COMMIT=16b00a0472611212f59e3ebf33641218296c2fc4       # v0.2.16-preview
export ANDROID_SDK_ROOT=$AR_TOOLS/android-sdk ANDROID_HOME=$AR_TOOLS/android-sdk   # two different ones stop Gradle
export JAVA_HOME=$AR_TOOLS/jdk17
export ORCA_KEYSTORE=${ORCA_KEYSTORE:-$ORCA_AR_HOME/debug.keystore}
export PATH=$AR_TOOLS/bin:$AR_TOOLS/pyenv/bin:$JAVA_HOME/bin:$PATH
# Compile jobs: one per core, but 3 GB of RAM each (libslic3r and CGAL files are big, and Windows needs its share)
_mem=$(awk '/MemTotal/{print int($2/1048576/3)}' /proc/meminfo); _cpu=$(nproc)
_jobs=$(( _mem < _cpu ? _mem : _cpu )); [ "$_jobs" -ge 1 ] || _jobs=1
export JOBS=${JOBS:-$_jobs}
