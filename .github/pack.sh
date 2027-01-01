# Makes the archive of a release from `build`, and tries out what is in it
set -e

jazz=$(ls build/jazz build/Release/jazz.exe 2>/dev/null | head -n 1)
name=$("$jazz" --version | tr -d '\r' | tr ' ' '-') # Like jazz-0.1.0-linux-x64
if [[ $GITHUB_REF == refs/tags/* && $name != "jazz-${GITHUB_REF_NAME#v}-"* ]]; then
  echo "The tag $GITHUB_REF_NAME needs the same version in CMakeLists.txt, not $name"
  exit 1
fi

format=TGZ
[[ $jazz == *.exe ]] && format=ZIP
cpack --config build/CPackConfig.cmake -C Release -G $format -B release \
  -D CPACK_PACKAGE_FILE_NAME="$name"
rm -rf release/_CPack_Packages

# As if somebody had downloaded it, with a package that it has to build
mkdir -p try
(cd try && cmake -E tar xf ../release/"$name".*)
"try/$name/jazz" "try/$name/examples/hello.jz"
"try/$name/jazz" "try/$name/examples/dice.jz" > dice.txt || true
cat dice.txt
grep -q '\[3,6,5\]' dice.txt
rm -rf try dice.txt
