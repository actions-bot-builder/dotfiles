#!/usr/bin/env bash
set -euo pipefail

version="$2"
tag="v$version"
source_commit="$(git rev-parse HEAD)"

prepare_release_commit() {
    if git rev-parse --verify --quiet "refs/tags/$tag" >/dev/null; then
        tag_commit="$(git rev-parse "$tag^{commit}")"
        if [ "$tag_commit" != "$source_commit" ] &&
            { [ "$(git rev-parse "$tag_commit^")" != "$source_commit" ] ||
              ! git diff --quiet "$source_commit" "$tag_commit" -- . ':!VERSION' ':!pyproject.toml'; }; then
            echo "Tag $tag does not match the source commit" >&2
            exit 1
        fi
        git checkout --detach "$tag_commit"
        test "$(python scripts/check_version.py --print)" = "$version"
    else
        python scripts/check_version.py --set "$version"
        if ! git diff --quiet -- VERSION pyproject.toml; then
            git -c user.name='github-actions[bot]' \
                -c user.email='41898282+github-actions[bot]@users.noreply.github.com' \
                commit -m "Release CommonUI $tag" -- VERSION pyproject.toml
        fi
    fi
    python scripts/check_version.py
}

case "$1" in
    build)
        prepare_release_commit
        mkdir -p dist/release
        git archive --format=tar.gz --prefix="commonui-$version/" \
            -o "dist/release/commonui-$version-src.tar.gz" HEAD

        cmake -S . -B build-dist -G Ninja \
            -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=clang++ \
            -DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_INSTALL_LIBDIR=lib \
            -DBUILD_TESTING=OFF -DCOMMON_QT_BUILD_GALLERY=ON
        cmake --build build-dist
        DESTDIR="$PWD/dist/stage" cmake --install build-dist
        bash scripts/package_smoke.sh "$PWD/dist/stage/usr"
        tar -C dist/stage -czf "dist/release/commonui-$version-arch-x86_64.tar.gz" usr

        python -m build --sdist --no-isolation --outdir dist .
        # Shiboken discovers the distro C++ headers through this compiler.
        CXX=c++ python -m pip wheel --no-build-isolation --no-deps \
            --wheel-dir dist/release "dist/commonui-$version.tar.gz"
        bash scripts/wheel_smoke.sh dist/release/*.whl
        python -m zipfile -e dist/release/*.whl dist/wheel-unpacked
        gitleaks dir --redact --no-banner dist/wheel-unpacked
        cp "dist/commonui-$version.tar.gz" dist/release/
        gitleaks dir --redact --no-banner --max-archive-depth 2 dist/release
        ;;
    publish)
        if ! git rev-parse --verify --quiet "refs/tags/$tag" >/dev/null; then
            git -c user.name='github-actions[bot]' \
                -c user.email='41898282+github-actions[bot]@users.noreply.github.com' \
                tag -a "$tag" -m "CommonUI $tag"
            git push origin "refs/tags/$tag"
        fi
        if ! draft="$(gh release view "$tag" --json isDraft --jq .isDraft)"; then
            gh release create "$tag" --verify-tag --draft --title "CommonUI $tag" --generate-notes
            draft=true
        fi
        if [ "$draft" = true ]; then
            gh release upload "$tag" dist/release/* --clobber
            gh release edit "$tag" --draft=false
        fi
        gh release view "$tag" --json assets --jq '.assets[].name' > dist/published-assets
        for artifact in dist/release/*; do
            grep -Fxq -- "${artifact##*/}" dist/published-assets
        done
        gh release download "$tag" --pattern "commonui-$version.tar.gz" --dir dist --clobber
        ;;
    *)
        echo "Usage: $0 build|publish VERSION" >&2
        exit 2
        ;;
esac
