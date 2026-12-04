#!/bin/sh
# lightc — <lightc/deflate.h> on real gzip files, against gzip -dc
#
# Decodes each gzip file with build/inflate-speed -c (tools/inflate-speed.c),
# which runs lc_inflate_step over its standard input a piece of 64 KiB at a
# time, as a program that unpacks a stream would, and with gzip -dc. Both
# must exit 0, and their outputs must be the same, byte for byte.
#
# Usage, from any directory, after ./configure release && ninja inflate-speed:
#
#   sh ci/inflate-check.sh [--speed] FILE...
#       Each FILE is a gzip file, such as a tarball.
#
#   sh ci/inflate-check.sh [--speed] --oci DIR...
#       Each DIR is an OCI image layout, as skopeo copy writes one to
#       oci:DIR: index.json, which names the image's manifest, and the
#       blobs, each at blobs/sha256/HEX, named by its SHA-256. For each
#       manifest that index.json names, the script reads the manifest, its
#       config and its layers, and checks that each blob it reads has the
#       SHA-256 its name and the digest that names it give; the config's
#       rootfs.diff_ids has an entry for each layer. Each layer whose media
#       type is gzip's (application/vnd.oci.image.layer.v1.tar+gzip, or
#       Docker's application/vnd.docker.image.rootfs.diff.tar.gzip) is then
#       decoded as a FILE is, and the SHA-256 of its decoded bytes must be
#       its diff_id: the layer unpacks to the tar the image was built from.
#       A layer of another media type is named and passed over; an image
#       with no gzip layer fails.
#
#   --speed  also times each file or layer: build/inflate-speed -c and
#            gzip -dc each decode it to /dev/null five times, one after the
#            other in turn, and the best of lightc's five may be at most
#            twice the best of gzip -dc's.
#
# INFLATE_SPEED is the program, build/inflate-speed of the tree by default,
# and INFLATE_RUN, when set, a command put before it, split at spaces:
# INFLATE_RUN=qemu-aarch64 runs an aarch64 build's under qemu-user. The
# script needs gzip, sha256sum, cmp and python3, which reads the JSON of an
# OCI layout and times the runs. It exits 1 when a check fails, saying
# which, and in GitHub Actions (GITHUB_ACTIONS=true) also as an error
# annotation, and 2 on wrong usage or a missing tool.

set -u

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
inflate=${INFLATE_SPEED:-$root/build/inflate-speed}
run=${INFLATE_RUN:-}
LC_ALL=C
export LC_ALL

speed=false oci=false
while [ $# -gt 0 ]; do
    case $1 in
        --speed) speed=true ;;
        --oci) oci=true ;;
        --) shift; break ;;
        -*) echo "inflate-check.sh: unknown option $1" >&2; exit 2 ;;
        *) break ;;
    esac
    shift
done
if [ $# -eq 0 ]; then
    echo "usage: sh ci/inflate-check.sh [--speed] FILE... | [--speed] --oci DIR..." >&2
    exit 2
fi
for tool in gzip sha256sum cmp python3; do
    command -v "$tool" > /dev/null 2>&1 || { echo "inflate-check.sh: no $tool on PATH" >&2; exit 2; }
done
if [ ! -x "$inflate" ]; then
    echo "inflate-check.sh: $inflate is not built: run ./configure release && ninja inflate-speed" >&2
    exit 2
fi

work=$(mktemp -d "${TMPDIR:-/tmp}/inflate-check.XXXXXX") || exit 2
trap 'rm -rf "$work"' EXIT
trap 'exit 1' INT TERM HUP

failed=0
# A failure: the line, and in GitHub Actions an annotation of it.
fail() {
    echo "FAIL: $*"
    if [ "${GITHUB_ACTIONS:-}" = true ]; then
        echo "::error title=inflate-check::$(printf '%s' "$*" | sed -e 's/%/%25/g' -e 's/\r/%0D/g')"
    fi
    failed=1
}

sha256_of() {
    sha256sum < "$1" | cut -c1-64
}

# The best of five runs of lightc and of gzip -dc, in turn, on the file $1,
# in nanoseconds: "LIGHTC GZIP".
best_times() {
    # INFLATE_RUN is split at spaces into the command's first words.
    # shellcheck disable=SC2086
    python3 -I - "$1" $run "$inflate" << 'EOF'
import subprocess, sys, time
path, command = sys.argv[1], sys.argv[2:]
def once(argv):
    with open(path, 'rb') as stdin, open('/dev/null', 'wb') as stdout:
        start = time.perf_counter_ns()
        status = subprocess.run(argv, stdin=stdin, stdout=stdout).returncode
        took = time.perf_counter_ns() - start
    if status != 0:
        sys.exit('%s exited with status %d' % (argv[0], status))
    return took
best = [None, None]
for _ in range(5):
    for i, argv in enumerate((command + ['-c'], ['gzip', '-dc'])):
        took = once(argv)
        best[i] = took if best[i] is None else min(best[i], took)
print(best[0], best[1])
EOF
}

# Decode the gzip file $1, named $2 in what it prints, both ways, and
# compare. With $3, the SHA-256 its decoded bytes must have. Returns 1 when
# a check failed.
check_gzip() {
    file=$1 label=$2 want=${3:-}
    # shellcheck disable=SC2086
    $run "$inflate" -c < "$file" > "$work/lightc" 2> "$work/lightc.err"
    lightc_status=$?
    gzip -dc < "$file" > "$work/gzip" 2> "$work/gzip.err"
    gzip_status=$?
    if [ "$gzip_status" -ne 0 ]; then
        if [ "$lightc_status" -ne 0 ]; then
            also="and inflate-speed -c with status $lightc_status: $(grep -m 1 . "$work/lightc.err")"
        else
            also="where inflate-speed -c decodes it"
        fi
        fail "$label: gzip -dc exited with status $gzip_status: $(grep -m 1 . "$work/gzip.err"); $also"
        return 1
    fi
    if [ "$lightc_status" -ne 0 ]; then
        fail "$label: inflate-speed -c exited with status $lightc_status, where gzip -dc decodes it: $(grep -m 1 . "$work/lightc.err")"
        return 1
    fi
    size=$(wc -c < "$work/gzip" | tr -d ' ')
    if ! cmp -s "$work/lightc" "$work/gzip"; then
        fail "$label: inflate-speed -c and gzip -dc differ: $(cd "$work" && cmp lightc gzip 2>&1 | head -n 1)"
        return 1
    fi
    sum=$(sha256_of "$work/lightc")
    if [ -n "$want" ] && [ "$sum" != "$want" ]; then
        fail "$label: decodes to $size bytes whose SHA-256 is $sum, not its diff_id's $want"
        return 1
    fi
    echo "PASS: $label: $(wc -c < "$file" | tr -d ' ') bytes decode to $size, the same as gzip -dc's, SHA-256 $sum${want:+, its diff_id}"
    if $speed; then
        if ! times=$(best_times "$file"); then
            fail "$label: a timed run failed"
            return 1
        fi
        lightc_ns=${times% *} gzip_ns=${times#* }
        ratio=$(python3 -I -c "import sys; print('%.2f' % (int(sys.argv[1]) / int(sys.argv[2])))" "$lightc_ns" "$gzip_ns")
        line="$label: inflate-speed -c $((lightc_ns / 1000)) us, gzip -dc $((gzip_ns / 1000)) us, the best of 5 each: $ratio times gzip -dc's"
        if [ "$lightc_ns" -gt $((2 * gzip_ns)) ]; then
            fail "SPEED $line, more than twice"
            return 1
        fi
        echo "SPEED: $line"
    fi
    return 0
}

# The layers of the OCI layout $1, one a line: the blob's path, its digest,
# its diff_id and its media type, tab-separated, after checking the digest
# of each manifest and config. Errors go to standard error, with status 1.
oci_layers() {
    python3 -I - "$1" << 'EOF'
import hashlib, json, os, sys
layout = sys.argv[1]
errors = 0
def error(text):
    global errors
    errors += 1
    print(text, file=sys.stderr)
def blob(digest, what):
    """The bytes of the blob named by digest, which must be their SHA-256."""
    algorithm, _, hex_ = digest.partition(':')
    path = os.path.join(layout, 'blobs', algorithm, hex_)
    if algorithm != 'sha256' or len(hex_) != 64:
        error('%s: %s is no sha256 digest' % (what, digest))
        return None
    try:
        data = open(path, 'rb').read()
    except OSError as e:
        error('%s: cannot read %s: %s' % (what, path, e.strerror))
        return None
    if hashlib.sha256(data).hexdigest() != hex_:
        error('%s: the SHA-256 of %s is %s, not its digest %s' % (what, path, hashlib.sha256(data).hexdigest(), digest))
        return None
    return data
def image(descriptor, what):
    media = descriptor.get('mediaType', '')
    data = blob(descriptor.get('digest', ''), what)
    if data is None:
        return
    document = json.loads(data)
    media = document.get('mediaType', media)
    if 'index' in media or 'manifest.list' in media:
        for i, child in enumerate(document.get('manifests', [])):
            image(child, '%s, manifest %d' % (what, i))
        return
    config = blob(document.get('config', {}).get('digest', ''), what + "'s config")
    if config is None:
        return
    diff_ids = json.loads(config).get('rootfs', {}).get('diff_ids', [])
    layers = document.get('layers', [])
    if len(diff_ids) != len(layers):
        error('%s: %d layers, and %d diff_ids in its config' % (what, len(layers), len(diff_ids)))
        return
    print('IMAGE\t%s\t%s\t%d' % (what, descriptor.get('digest'), len(layers)))
    for layer, diff_id in zip(layers, diff_ids):
        digest = layer.get('digest', '')
        hex_ = digest.partition(':')[2]
        print('LAYER\t%s\t%s\t%s\t%s' % (os.path.join(layout, 'blobs', 'sha256', hex_), digest, diff_id,
                                          layer.get('mediaType', '')))
try:
    index = json.load(open(os.path.join(layout, 'index.json')))
except (OSError, ValueError) as e:
    sys.exit('%s: cannot read index.json: %s' % (layout, e))
manifests = index.get('manifests', [])
if not manifests:
    error('%s: index.json names no manifest' % layout)
for i, descriptor in enumerate(manifests):
    image(descriptor, '%s: manifest %d' % (layout, i) if len(manifests) > 1 else layout)
sys.exit(1 if errors else 0)
EOF
}

check_oci() {
    dir=$1
    if ! oci_layers "$dir" > "$work/layers" 2> "$work/layers.err"; then
        while IFS= read -r line; do fail "$line"; done < "$work/layers.err"
        [ -s "$work/layers.err" ] || fail "$dir: cannot read the layout"
        return
    fi
    image= gzip_layers=0
    tab=$(printf '\t')
    while IFS=$tab read -r kind a b c d; do
        case $kind in
        IMAGE)
            # An image of no gzip layer checks nothing.
            if [ -n "$image" ] && [ "$gzip_layers" -eq 0 ]; then
                fail "$image: no gzip layer to check"
            fi
            image=$a gzip_layers=0
            echo "--- $a: manifest $b, $c layers ---"
            ;;
        LAYER)
            path=$a digest=$b diff_id=$c media=$d
            case $media in
            application/vnd.oci.image.layer.v1.tar+gzip | application/vnd.docker.image.rootfs.diff.tar.gzip) ;;
            *)
                echo "SKIP: layer $digest: media type $media, not gzip"
                continue
                ;;
            esac
            gzip_layers=$((gzip_layers + 1))
            # The blob is the bytes its digest names.
            sum=$(sha256_of "$path")
            if [ "sha256:$sum" != "$digest" ]; then
                fail "layer $digest: its blob's SHA-256 is sha256:$sum"
                continue
            fi
            case $diff_id in
            sha256:????????????????????????????????????????????????????????????????) ;;
            *)
                fail "layer $digest: its diff_id $diff_id is no sha256 digest"
                continue
                ;;
            esac
            check_gzip "$path" "layer $digest" "${diff_id#sha256:}"
            ;;
        esac
    done < "$work/layers"
    if [ -n "$image" ] && [ "$gzip_layers" -eq 0 ]; then
        fail "$image: no gzip layer to check"
    fi
}

for target in "$@"; do
    if $oci; then
        if [ ! -d "$target" ]; then
            fail "$target: no such directory"
            continue
        fi
        check_oci "$target"
    else
        if [ ! -f "$target" ]; then
            fail "$target: no such file"
            continue
        fi
        check_gzip "$target" "$target"
    fi
done

echo
if [ "$failed" -ne 0 ]; then
    echo "inflate-check.sh: a check failed."
    exit 1
fi
echo "inflate-check.sh: every stream decoded to gzip -dc's bytes."
