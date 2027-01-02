# Makes the archive of a release from `build`, and tries out what is in it
set -e

jazz=$(ls build/jazz build/jazz.exe 2>/dev/null | head -n 1)
name=$("$jazz" --version | tr -d '\r' | tr ' ' '-') # Like jazz-0.1.0-linux-x64
if [[ $GITHUB_REF == refs/tags/* && $name != "jazz-${GITHUB_REF_NAME#v}-"* ]]; then
  echo "The tag $GITHUB_REF_NAME needs the same version in include/jz.h, not $name"
  exit 1
fi

# In `build`, everything is next to jazz already
mkdir -p release "pack/$name"
for file in "$jazz" build/libjz.so build/libjz.dylib build/jz.dll build/jz.lib; do
  [[ -f $file ]] && cp "$file" "pack/$name"
done
cp -r build/lib build/include examples LICENSE "pack/$name"
rm -rf "pack/$name"/examples/packages/*/build
cp subprojects/yyjson-*/LICENSE "pack/$name/LICENSE-yyjson"

# As if somebody had downloaded it, with a package that it has to build
mkdir try
if [[ $jazz == *.exe ]]; then
  python -m zipfile -c "release/$name.zip" "pack/$name"
  python -m zipfile -e "release/$name.zip" try
else
  tar -czf "release/$name.tar.gz" -C pack "$name"
  tar -xzf "release/$name.tar.gz" -C try
fi
"try/$name/jazz" "try/$name/examples/hello.jz"
"try/$name/jazz" "try/$name/examples/dice.jz" > dice.txt || true
cat dice.txt
grep -q '\[3,6,5\]' dice.txt
rm -rf pack try dice.txt
