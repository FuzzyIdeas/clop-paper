.PHONY: build build-x64 universal check test lint typecheck smoke regress fuzz clean

build: core/third_party/jpegli/mac-arm64/libjpegli-static.a cli/prebuilt/qpdf
	core/build/apply-tree.sh
	core/build/build-native.sh
	sdk/native/build-dylib.sh

build-x64: core/third_party/jpegli/mac-x64/libjpegli-static.a
	TARGET_CPU=x64 core/build/apply-tree.sh
	ARCH=x86_64 core/build/build-native.sh
	ARCH=x86_64 sdk/native/build-dylib.sh

universal: build build-x64
	mkdir -p cli/prebuilt/universal
	lipo -create cli/prebuilt/clop-paper cli/prebuilt/x64/clop-paper -output cli/prebuilt/universal/clop-paper

core/third_party/jpegli/mac-arm64/libjpegli-static.a: core/build/build-jpegli-mac.sh
	core/build/build-jpegli-mac.sh arm64

core/third_party/jpegli/mac-x64/libjpegli-static.a: core/build/build-jpegli-mac.sh
	core/build/build-jpegli-mac.sh x86_64

cli/prebuilt/qpdf: cli/build-qpdf.sh
	cli/build-qpdf.sh

check: typecheck lint test version-check

typecheck:
	npm run --silent typecheck

lint:
	npm run --silent lint

test:
	npm run --silent test

version-check:
	@node -e "const p=require('./package.json').version;const h=require('fs').readFileSync('sdk/native/cpaper.h','utf8').match(/CPAPER_VERSION \"(.*)\"/)[1];if(p!==h){console.error('version drift: package.json '+p+' vs cpaper.h '+h);process.exit(1)};console.log('version '+p)"

smoke:
	node dist/scripts/smoke.js "$${PDF:?set PDF=path/to.pdf}"

regress:
	npm run --silent build
	python3 tests/regression/fetch.py
	node tests/regression/regress.mjs

fuzz:
	scripts/build-fuzz.sh && ./fuzz/out/fuzz_compress -max_total_time=60 fuzz/corpus

clean:
	rm -rf dist core/build/out fuzz/out
