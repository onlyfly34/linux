#!/usr/bin/env bash
# Generate the filogic-X branches from OpenWrt's kernel patches plus mtk-openwrt-feeds.
#
# usage: gen-filogic.sh generate filogic.conf     needs no credentials, pushes nothing
#        PUSH_URL=... gen-filogic.sh push         pushes what "generate" left in $WORK
#
#   WORK      working directory (default ./filogic-work). Keep it between the two steps.
#   REPO_URL  this repository, read-only: where the base commit and the current branch
#             come from (default https://github.com/onlyfly34/linux.git)
#   FORCE=1   regenerate even if the inputs did not change
#   OPENWRT_URL, FEEDS_URL, STABLE_URL  override the upstreams
#
# The result is one commit per patch on top of the stable release OpenWrt pins, in the
# order OpenWrt's build applies them. Nothing is compiled.
#
# - The inputs (base, files, patches) are hashed and recorded in the last commit. Same
#   inputs: nothing to do. OpenWrt commits that do not touch them do not count.
# - Same inputs give the same commit ids: dates come from the patches and the base.
# - The first patch that does not apply fails the branch and the old one stays as it is.
# - Every generated version gets a tag, <branch>-<date>. The branch itself is replaced, so
#   never commit on it. A branch whose tip is not one of those tags is not touched.
# - Not included: the PHY firmware autobuild copies to drivers/base/firmware_loader/builtin
#   (no vendor binaries here). To build with autobuild's .config, supply those files or
#   clear CONFIG_EXTRA_FIRMWARE.
# - The inputs are other people's files and the result is published. So they never get
#   near a git directory (hooks, config), and symlinks among them are refused.
set -uo pipefail
export LC_ALL=C TZ=UTC		# OpenWrt's Makefile sets both, patch order depends on it
umask 022

# Raise this when a change in this script should regenerate the branches.
GENERATOR=1
BOT_NAME='github-actions[bot]'
BOT_EMAIL='41898282+github-actions[bot]@users.noreply.github.com'

REPO_URL=${REPO_URL:-https://github.com/onlyfly34/linux.git}
OPENWRT_URL=${OPENWRT_URL:-https://github.com/openwrt/openwrt.git}
FEEDS_URL=${FEEDS_URL:-https://github.com/mediatek/mtk-openwrt-feeds.git}
STABLE_URL=${STABLE_URL:-https://git.kernel.org/pub/scm/linux/kernel/git/stable/linux.git}
WORK=${WORK:-$PWD/filogic-work}
out=${GITHUB_STEP_SUMMARY:-/dev/stdout}

# Only this script's settings: no hooks, signing or line-ending conversion of the user's.
export GIT_CONFIG_GLOBAL=/dev/null GIT_CONFIG_NOSYSTEM=1 GIT_TERMINAL_PROMPT=0

log() { echo "gen-filogic: $*" >&2; }
err() { echo "${GITHUB_ACTIONS:+::error::}gen-filogic: $*" >&2; }
# note <branch> <base> <openwrt> <feeds> <result>
note() { echo "| $1 | $2 | $3 | $4 | $5 |" >>"$out"; }
# Each step has its own summary on GitHub, so each command writes the table header.
table() {
	{ echo "### $1"
	  echo "| branch | base | OpenWrt | mtk-openwrt-feeds | result |"
	  echo "|---|---|---|---|---|"; } >>"$out"
}
# Show a log without letting its lines be taken for GitHub workflow commands.
show() { sed 's/^/  | /' "$1" >&2; }

# Fail if $1 is, contains, or is reached through a symlink, or contains a .git. $1 has to
# be an absolute path without symlinks of its own ($WORK is).
plain() {
	local bad
	[ "$(realpath "$1")" = "$1" ] || { err "$1 is behind a symlink"; return 1; }
	bad=$(find "$1" \( -type l -o -name .git \) -print -quit) || return 1
	[ -z "$bad" ] || { err "refusing $bad"; return 1; }
}

# Copy the contents of $1 over $2, like autobuild's "cp -afL".
overlay() {
	local d
	[ -d "$1" ] || return 0
	plain "$1" || return 1
	while IFS= read -r -d '' d; do
		[ ! -L "$2/$d" ] || { err "$2/$d is a symlink"; return 1; }
	done < <(cd "$1" && find . -type d -printf '%P\0')
	mkdir -p "$2" && cp -af --remove-destination "$1/." "$2/"
}

# Apply every *.patch under $1 to the OpenWrt tree $2.
apply_tree_patches() {
	local p
	[ -d "$1" ] || return 0
	while IFS= read -r -d '' p; do
		if ! patch -f -s -p1 --no-backup-if-mismatch -d "$2" -i "$p" >"$WORK/patch.log" 2>&1; then
			err "OpenWrt tree: ${p#"$WORK"/} does not apply"
			show "$WORK/patch.log"
			return 1
		fi
	done < <(find "$1" -name '*.patch' -print0 | sort -z)
}

# Delete from the OpenWrt tree $2 what the list $1 names (globs allowed).
remove_listed() {
	local line f dir
	[ -f "$1" ] || return 0
	while IFS= read -r line || [ -n "$line" ]; do
		line=${line%$'\r'}
		[ -z "$line" ] && continue
		case "/$line/" in
		*/../* | *[[:space:]]*) err "refusing entry '$line' in $1"; return 1 ;;
		esac
		for f in "$2"/$line; do		# may be a glob
			[ -e "$f" ] || [ -L "$f" ] || continue
			dir=$(realpath -e "$(dirname "$f")") || return 1
			case "$dir/" in "$2"/*) ;; *) err "'$line' in $1 leads out of the tree"; return 1 ;; esac
			rm -rf -- "$f" || return 1
		done
	done <"$1"
}

# Shallow clone of branch $2 of $1 into $3.
clone() {
	rm -rf "$3"
	git clone -q --depth=1 --single-branch --no-tags ${2:+-b "$2"} "$1" "$3"
}

# Put mtk-openwrt-feeds on top of the OpenWrt tree $1, in the order of autobuild.sh:
# patches, then the remove list, then files; first the feed itself, then each layer.
# patches-feeds is left out, it patches OpenWrt's package feeds and not the kernel.
compose() {
	local tree=$1 dir=$2 layers=$3 feeds=$WORK/feeds layer l
	apply_tree_patches "$feeds/$dir/patches-base" "$tree" &&
	remove_listed "$feeds/common/remove_list.txt" "$tree" &&
	remove_listed "$feeds/$dir/remove_list.txt" "$tree" &&
	overlay "$feeds/common/files" "$tree" "$feeds" &&
	overlay "$feeds/$dir/files" "$tree" "$feeds" || return 1
	for layer in ${layers//,/ }; do
		l=$feeds/autobuild/unified/$layer
		# "global" has nothing for 25.12. Any other layer without the directory was moved,
		# and the branch would silently lose its patches.
		[ -d "$l/$dir" ] || { [ "$layer" = global ] && [ -d "$l" ]; } ||
			{ err "no $dir in the autobuild layer '$layer'"; return 1; }
		# "global" keeps its common part in common/, the other layers at the top.
		local common=$l
		[ "$layer" = global ] && common=$l/common
		apply_tree_patches "$l/$dir/patches-base" "$tree" &&
		apply_tree_patches "$l/$dir/patches" "$tree" &&
		remove_listed "$common/remove_list.txt" "$tree" &&
		remove_listed "$l/$dir/remove_list.txt" "$tree" &&
		overlay "$common/files" "$tree" "$feeds" &&
		overlay "$l/$dir/files" "$tree" "$feeds" || return 1
	done
}

# git for the kernel tree. The git directory is outside of the tree, where no patch can
# write to it.
kgit() { git --git-dir="$linux.git" --work-tree="$linux" -c core.hooksPath=/dev/null "$@"; }

# Commit everything in the kernel tree. $1 message file, $2.. "git commit" options.
commit_all() {
	local msg=$1
	shift
	(cd "$linux" && kgit add -A -f .) &&
	kgit commit -q --allow-empty --no-verify --cleanup=whitespace -F "$msg" "$@"
}

# Write the message for patch $1, named $2 in the OpenWrt tree, to $WORK/msg and set
# name, email and date. Many MediaTek patches have notes in front of the mail, or only
# notes ("---", "[v2] title", text, "---"), or "git show" output.
read_header() {
	local text=$WORK/text mail=$WORK/mail info=$WORK/info body=$WORK/body subject="" title
	name="" email="" date=""
	# What is in front of the diff. The notes' separators are a bare "---".
	sed -E '/^(diff |--- .|Index: )/,$d' "$1" >"$text"
	: >"$body"
	sed -nE '/^(From [0-9a-f]{40} |From: |Author: )/,$p' "$text" | sed '1,/^$/s/^Author: /From: /' >"$mail"
	if [ -s "$mail" ] && git mailinfo -b --no-scissors "$body" /dev/null <"$mail" >"$info" 2>/dev/null; then
		name=$(sed -n 's/^Author: //p' "$info")
		email=$(sed -n 's/^Email: //p' "$info")
		subject=$(sed -n 's/^Subject: //p' "$info")
		date=$(sed -n 's/^Date: //p' "$info")
	fi
	title=$(sed -E '/^(---)?[[:space:]]*$/d; s/^\[v[0-9]+\] *//' "$text" | sed -n 1p)
	case "$title" in "From "* | From:* | Author:* | "commit "* | Date:* | Subject:*) title="" ;; esac
	if [ -z "$name" ] || [ -z "$email" ]; then
		[ ! -s "$mail" ] || log "no author found in $2"
		name=$BOT_NAME email=$BOT_EMAIL
		# The notes are all there is: the first line is the title, the rest the body.
		[ -z "$title" ] || sed -E '/^---[[:space:]]*$/d' "$text" | sed '1,/[^[:space:]]/d' >"$body"
	fi
	[ -n "$subject" ] || subject=${title:-$(basename "$1" .patch)}
	{ [ -n "$date" ] && date -d "$date" >/dev/null 2>&1; } || date=$base_date
	{ printf '%s\n\n' "$subject"; cat "$body"; printf '\nOpenWrt-Patch: %s\n' "$2"; } >"$WORK/msg"
}

# Commit the patch $1 (already applied), named $2 in the OpenWrt tree.
commit_patch() {
	local name email date
	read_header "$1" "$2"
	commit_all "$WORK/msg" --author="$name <$email>" --date="$date"
}

# Value of trailer $1 in the message on stdin.
trailer() { sed -n "s/^$1: //p" | tail -1; }

generate_one() {
	local branch=$1 kernel=$2 owbranch=$3 dir=$4 layers=$5
	local tree=$WORK/openwrt inputs=$WORK/inputs linux=$WORK/linux-$branch
	local owrev feedrev ver tagsha cur curmsg tags fp d p f n=0 total base_date tag i
	local patchdirs="generic/backport-$kernel generic/pending-$kernel generic/hack-$kernel mediatek/patches-$kernel"
	local filedirs="generic/files generic/files-$kernel mediatek/files mediatek/files-$kernel"

	owshort="" feedshort="" ver=""
	fail() { err "$branch: $1"; note "$branch" "$ver" "$owshort" "$feedshort" "**$1**"; }

	clone "$OPENWRT_URL" "$owbranch" "$tree" || { fail "cannot clone OpenWrt $owbranch"; return 1; }
	owrev=$(git -C "$tree" rev-parse HEAD); owshort=${owrev:0:12}
	feedrev=$(git -C "$WORK/feeds" rev-parse HEAD); feedshort=${feedrev:0:12}
	[ -d "$WORK/feeds/$dir" ] || { fail "no $dir in mtk-openwrt-feeds"; return 1; }
	rm -rf "$tree/.git"		# not needed any more, and patches are applied here
	compose "$tree" "$dir" "$layers" || { fail "mtk-openwrt-feeds does not apply to OpenWrt"; return 1; }

	# The stable release these patches are made for.
	f=$tree/target/linux/generic/kernel-$kernel
	grep -q "^LINUX_VERSION-$kernel *=" "$f" || { fail "no kernel version in ${f#"$tree"/}"; return 1; }
	ver=$(sed -n "s/^LINUX_VERSION-$kernel *= *//p" "$f")
	[[ $ver =~ ^(\.[0-9]+)?$ ]] || { fail "cannot read the kernel version"; return 1; }
	ver=v$kernel$ver
	tagsha=$(git ls-remote "$STABLE_URL" "refs/tags/$ver^{}" | cut -f1)
	[ -n "$tagsha" ] || { fail "no $ver on kernel.org"; return 1; }

	# Everything that decides the result, hashed as one git tree.
	rm -rf "$inputs" "$inputs.git"; mkdir -p "$inputs"; git init -q --bare "$inputs.git"
	for d in $filedirs $patchdirs; do
		[ -d "$tree/target/linux/$d" ] || continue
		if ! { plain "$tree/target/linux/$d" && mkdir -p "$inputs/${d%/*}" &&
		       cp -a "$tree/target/linux/$d" "$inputs/$d"; }; then
			fail "cannot copy $d"; return 1
		fi
	done
	for d in $patchdirs; do
		[ -n "$(find "$inputs/$d" -name '*.patch' 2>/dev/null | head -1)" ] || { fail "no patches in $d"; return 1; }
		# OpenWrt's build would treat these differently. Not used as of 25.12.
		f=$(find "$inputs/$d" -mindepth 1 ! -name '*.patch' | head -1)
		[ -z "$f" ] || { fail "unexpected ${f#"$inputs"/}"; return 1; }
	done
	fp=$(cd "$inputs" && export GIT_DIR=$inputs.git GIT_WORK_TREE=$inputs && git add -A -f . && git write-tree) || { fail "cannot hash the inputs"; return 1; }

	# What the branch was made from last time.
	cur=$(git ls-remote "$REPO_URL" "refs/heads/$branch") || { fail "cannot read $REPO_URL"; return 1; }
	cur=${cur%%[[:space:]]*}
	tags=$(git ls-remote "$REPO_URL" "refs/tags/$branch-*") || { fail "cannot read the tags"; return 1; }
	if [ -n "$cur" ]; then
		rm -rf "$WORK/state.git"; git init -q --bare "$WORK/state.git"
		git -C "$WORK/state.git" remote add origin "$REPO_URL"
		git -C "$WORK/state.git" fetch -q --no-tags --depth=1 --filter=tree:0 origin "$cur" ||
			{ fail "cannot read the current branch"; return 1; }
		curmsg=$(git -C "$WORK/state.git" log -1 --format=%B "$cur")
		# Branch and tag are pushed together. A tip without a tag is somebody's work, also
		# when an amended or rebased commit kept the generated message.
		if [ -z "$(trailer Filogic-Inputs <<<"$curmsg")" ] || ! grep -q "^$cur.*^{}\$" <<<"$tags"; then
			fail "the tip ${cur:0:12} is not a generated version ($branch-<date> tag), not replacing it"; return 1
		fi
		if [ "${FORCE:-0}" != 1 ] &&
		   [ "$(trailer Filogic-Inputs <<<"$curmsg")" = "$fp" ] &&
		   [ "$(trailer Filogic-Base <<<"$curmsg")" = "$ver $tagsha" ] &&
		   [ "$(trailer Filogic-Generator <<<"$curmsg")" = "$GENERATOR" ]; then
			log "$branch: up to date"
			note "$branch" "$ver" "$owshort" "$feedshort" "up to date"
			return 0
		fi
	fi

	# The base has to be in this repository already, through the linux-X.y mirror.
	rm -rf "$linux" "$linux.git"; mkdir "$linux"; kgit init -q
	if ! kgit fetch -q --no-tags --depth=1 "$REPO_URL" "$tagsha" 2>"$WORK/fetch.log"; then
		show "$WORK/fetch.log"
		if grep -q 'not our ref' "$WORK/fetch.log"; then
			echo "${GITHUB_ACTIONS:+::warning::}gen-filogic: $branch: waiting for $ver in linux-$kernel.y" >&2
			note "$branch" "$ver" "$owshort" "$feedshort" "skipped: the linux-$kernel.y mirror does not have $ver yet"
			return 0
		fi
		fail "cannot fetch $ver"; return 1
	fi
	kgit checkout -q -b "$branch" "$tagsha" || { fail "cannot check out $ver"; return 1; }
	kgit config gc.auto 0
	base_date=$(kgit log -1 --format=%cI "$tagsha")
	export GIT_AUTHOR_NAME=$BOT_NAME GIT_AUTHOR_EMAIL=$BOT_EMAIL GIT_AUTHOR_DATE=$base_date
	export GIT_COMMITTER_NAME=$BOT_NAME GIT_COMMITTER_EMAIL=$BOT_EMAIL GIT_COMMITTER_DATE=$base_date

	for d in $filedirs; do
		[ -d "$inputs/$d" ] || continue
		printf 'filogic: add OpenWrt target/linux/%s\n' "$d" >"$WORK/msg"
		if ! { overlay "$inputs/$d" "$linux" && commit_all "$WORK/msg"; }; then
			fail "cannot add $d"; return 1
		fi
	done

	total=$(for d in $patchdirs; do find "$inputs/$d" -name '*.patch'; done | wc -l)
	for d in $patchdirs; do
		log "$branch: $d"
		for p in "$inputs/$d"/*.patch; do
			f=$d/${p##*/}
			n=$((n + 1))
			if ! patch -f -p1 --no-backup-if-mismatch -d "$linux" -i "$p" >"$WORK/patch.log" 2>&1; then
				show "$WORK/patch.log"
				fail "$f does not apply ($n of $total)"
				return 1
			fi
			commit_patch "$p" "$f" || { fail "cannot commit $f"; return 1; }
		done
	done

	cat >"$WORK/msg" <<-END
		$branch: $ver + OpenWrt $owbranch + mtk-openwrt-feeds $dir

		Generated by scripts/gen-filogic.sh on main, $total patches. Do not commit on
		this branch, it is replaced when the patches change.

		Filogic-Base: $ver $tagsha
		Filogic-OpenWrt: $owrev
		Filogic-Feeds: $feedrev
		Filogic-Layers: $layers
		Filogic-Inputs: $fp
		Filogic-Generator: $GENERATOR
	END
	commit_all "$WORK/msg" || { fail "cannot write the last commit"; return 1; }

	# <branch>-<date>, with .2, .3... if that day already has one.
	tag=$branch-$(date -u +%Y%m%d)
	i=1; d=$tag
	while grep -q "refs/tags/$tag\$" <<<"$tags"; do i=$((i + 1)); tag=$d.$i; done
	kgit tag -a -F "$WORK/msg" "$tag" || { fail "cannot tag"; return 1; }

	printf '%s\t%s\t%s\t%s\t%s\t%s\n' "$branch" "${cur:--}" "$tag" "$ver" "$owshort" "$feedshort" >>"$WORK/push.list"
	log "$branch: generated $(kgit rev-parse --short=12 HEAD), $total patches, tag $tag"
}

generate() {
	local conf rc=0 seen=0 branch kernel owbranch dir layers
	conf=$(realpath -e "${1:?usage: gen-filogic.sh generate filogic.conf}") || return 1
	mkdir -p "$WORK" && WORK=$(realpath "$WORK") && : >"$WORK/push.list" || return 1
	clone "$FEEDS_URL" "" "$WORK/feeds" || { err "cannot clone mtk-openwrt-feeds"; return 1; }
	while read -r branch kernel owbranch dir layers || [ -n "$branch" ]; do
		case "${branch:-#}" in \#*) continue ;; esac
		seen=1
		[ -n "$layers" ] || { err "bad line for $branch in $1"; rc=1; continue; }
		# A subshell: one branch that fails must not affect the next.
		(generate_one "$branch" "$kernel" "$owbranch" "$dir" "$layers") </dev/null || rc=1
	done <"$conf"
	[ $seen = 1 ] || { err "no branches in $1"; rc=1; }
	return $rc
}

push() {
	local rc=0 branch old tag ver ow feed new linux
	: "${PUSH_URL:?PUSH_URL is not set}"
	WORK=$(realpath -e "$WORK") && [ -f "$WORK/push.list" ] || { err "run generate first"; return 1; }
	[ -s "$WORK/push.list" ] || { log "nothing to push"; return 0; }
	table "Pushed branches"
	while IFS=$'\t' read -r branch old tag ver ow feed; do
		[ "$old" = - ] && old=""
		linux=$WORK/linux-$branch
		new=$(kgit rev-parse HEAD) || { rc=1; continue; }
		# The lease: the branch must still be what "generate" saw (empty: not exist).
		if kgit -c push.negotiate=true push -q --no-verify --atomic --force-with-lease="refs/heads/$branch:$old" \
			"$PUSH_URL" "$new:refs/heads/$branch" "refs/tags/$tag" </dev/null; then
			note "$branch" "$ver" "$ow" "$feed" "${old:0:12} -> ${new:0:12}, tag $tag"
		else
			err "$branch: push refused"
			note "$branch" "$ver" "$ow" "$feed" "**push refused**"
			rc=1
		fi
	done <"$WORK/push.list"
	return $rc
}

cmd=${1:-}
shift
case "$cmd" in
generate)
	table "Generated branches"
	generate "$@" ;;
push) push ;;
*) echo "usage: gen-filogic.sh generate filogic.conf | push" >&2; exit 2 ;;
esac
