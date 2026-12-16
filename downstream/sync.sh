#!/usr/bin/env bash
# Produce the same candidate commit for the same upstream and downstream revisions.
set -euo pipefail

target=${1:?usage: sync.sh upstream-ref output-directory}
mkdir -p "${2:?missing output directory}"
output=$(cd "$2" && pwd)
root=$(git rev-parse --show-toplevel)
cd "$root"
base_tag=$(cat downstream/upstream-base)
base=$(git rev-parse "refs/tags/$base_tag^{commit}")
head=$(git rev-parse HEAD)
next=$(git rev-parse "$target^{commit}")
git merge-base --is-ancestor "$base" "$head"
if [[ -n $(git rev-list --merges "$base..$head") ]]; then
    echo 'The downstream patch stack must have linear history.' >&2
    exit 1
fi

work=$(mktemp -d)
cleanup() {
    git -C "$root" worktree remove --force "$work" >/dev/null 2>&1 || true
    rmdir "$work" 2>/dev/null || true
}
trap cleanup EXIT
git worktree add --detach "$work" "$next"
git log --reverse --format='%H %s' "$base..$head" >"$output/patches.txt"
for commit in $(git rev-list --reverse "$base..$head"); do
    if ! GIT_COMMITTER_NAME='Blit SDL Maintainers' GIT_COMMITTER_EMAIL='blit-sdl@users.noreply.github.com' \
        GIT_COMMITTER_DATE="$(git show -s --format=%cI "$commit")" \
        git -C "$work" -c rerere.enabled=false cherry-pick --allow-empty --no-gpg-sign "$commit"; then
        git -C "$work" status --short >&2
        echo "Resolve downstream commit $commit against $next before qualification." >&2
        exit 1
    fi
done
candidate=$(git -C "$work" rev-parse HEAD)
git -C "$work" diff --check "$next"
# Exclude the upstream base from the bundle. A worker obtains it directly from SDL.
git -C "$work" bundle create "$output/candidate.bundle" HEAD "^$next"
cat >"$output/revisions.txt" <<REVISIONS
upstream_ref=$target
comparison_base=$base
upstream_commit=$next
downstream_head=$head
candidate_commit=$candidate
REVISIONS
