#!/usr/bin/env python3
"""Collect the issue plan for the Ondos repository.

Reads every issue: its module tag ("[A]", "[A, C]", "[Shared]", "[INT]"), milestone,
assignees, proposed owner (from the issue text), "blocked by" links, the pull requests
that close it and the pull requests that only mention it, with one paged GraphQL query.
Writes one JSON file used by dashboard/plan.html, which picks the issues of each tab.

Needs GITHUB_TOKEN and GITHUB_REPOSITORY. Only the Python standard library is used.
"""
import argparse
import datetime as dt
import json
import os
import re
import sys
import time
import urllib.error
import urllib.request

from collect_stats import People

HERE = os.path.dirname(os.path.abspath(__file__))
TITLE = re.compile(r"^\[([^\]]+)\]\s*(.+)$")
MODULES = set("ABCDE")
PROJECT_LANE = "S"  # [Shared], [INT] and issues without a module tag
OLD_MODULE = re.compile(r"^\[[A-E]\]")  # the one-module titles of the module demo map
PROPOSED = re.compile(r"^\*\*Proposed owner:\*\*\s*([^(;\n]*)", re.M)
TEST = re.compile(r"^Test\s+(?=[A-E]-T\d+)")
QUERY = """
query($owner: String!, $name: String!, $after: String) {
  repository(owner: $owner, name: $name) {
    issues(first: 50, after: $after, states: [OPEN, CLOSED]) {
      pageInfo { hasNextPage endCursor }
      nodes {
        number title state closedAt body
        milestone { title }
        assignees(first: 10) { nodes { login } }
        blockedBy(first: 50) { nodes { number } }
        closedByPullRequestsReferences(first: 10, includeClosedPrs: true) {
          nodes { number state isDraft }
        }
        timelineItems(first: 30, itemTypes: [CROSS_REFERENCED_EVENT]) {
          nodes { ... on CrossReferencedEvent { source {
            ... on PullRequest { number state isDraft repository { nameWithOwner } }
          } } }
        }
      }
    }
  }
}
"""
# GitHub answers 502/503/504 when a GraphQL query runs past its ~10 s limit or
# the service is busy. Such an error passes, so the request is sent again.
RETRY_STATUS = {502, 503, 504}
RETRY_WAIT_S = (5, 15, 30)


def post_with_retry(req):
    for wait in RETRY_WAIT_S + (None,):
        try:
            with urllib.request.urlopen(req, timeout=30) as r:
                return json.loads(r.read().decode())
        except urllib.error.HTTPError as e:
            if e.code not in RETRY_STATUS or wait is None:
                raise
            print(f"GitHub answered {e.code}, trying again in {wait} s", file=sys.stderr)
            time.sleep(wait)


def graphql(token, query, variables):
    body = json.dumps({"query": query, "variables": variables}).encode()
    req = urllib.request.Request("https://api.github.com/graphql", data=body, headers={
        "Authorization": f"Bearer {token}",
        "Content-Type": "application/json",
        "User-Agent": "ondos-issue-plan",
    })
    out = post_with_retry(req)
    if out.get("errors"):
        raise RuntimeError(f"GraphQL errors: {out['errors']}")
    return out["data"]


def fetch_issues(repo, token):
    owner, name = repo.split("/", 1)
    nodes, after = [], None
    while True:
        page = graphql(token, QUERY, {"owner": owner, "name": name, "after": after})["repository"]["issues"]
        nodes.extend(page["nodes"])
        if not page["pageInfo"]["hasNextPage"]:
            return nodes
        after = page["pageInfo"]["endCursor"]


def status_of(node):
    """One status per issue, from the issue state and the pull requests that close it."""
    prs = node["closedByPullRequestsReferences"]["nodes"]
    merged = any(p["state"] == "MERGED" for p in prs)
    if node["state"] == "CLOSED":
        return "merged" if merged else "closed"
    if merged:
        return "pr_merged_issue_open"
    open_prs = [p for p in prs if p["state"] == "OPEN"]
    if any(not p["isDraft"] for p in open_prs):
        return "pr_open"
    if open_prs:
        return "pr_draft"
    return "no_pr"


def pr_entry(p):
    return {"n": p["number"], "s": p["state"].lower(), "d": p["isDraft"]}


def refs_of(node, repo):
    """Pull requests of this repository that mention the issue but do not close it."""
    closing = {p["number"] for p in node["closedByPullRequestsReferences"]["nodes"]}
    found = {}
    for item in node["timelineItems"]["nodes"]:
        src = (item or {}).get("source") or {}
        if "number" not in src or src["number"] in closing:
            continue  # the source is an issue, or a pull request already listed as closing
        if src["repository"]["nameWithOwner"].lower() != repo.lower():
            continue
        found[src["number"]] = pr_entry(src)
    return [found[n] for n in sorted(found)]


def lane_and_title(full_title):
    """The lane is the first module of the title tag; [Shared], [INT] and untagged issues go to the project lane."""
    m = TITLE.match(full_title)
    if not m:
        return PROJECT_LANE, full_title
    tag, title = m.groups()
    first = tag.split(",")[0].strip()
    return (first if first in MODULES else PROJECT_LANE), title


def build_plan(nodes, people, repo):
    """Turn every issue into the page's issue and edge lists."""
    issues = []
    for node in nodes:
        lane, title = lane_and_title(node["title"])
        assignees = [people.short(a["login"]) for a in node["assignees"]["nodes"]]
        issues.append({
            "n": node["number"],
            "m": lane,
            "t": TEST.sub("", title),
            "x": bool(TEST.match(title)),
            "ms": (node.get("milestone") or {}).get("title"),
            "old": bool(OLD_MODULE.match(node["title"])),
            "a": assignees,
            "po": [] if assignees else people.proposed(node.get("body") or ""),
            "s": status_of(node),
            "prs": [pr_entry(p) for p in node["closedByPullRequestsReferences"]["nodes"]],
            "refs": refs_of(node, repo),
            "closed": node["closedAt"],
        })
    kept = {i["n"] for i in issues}
    edges = sorted([b["number"], node["number"]]
                   for node in nodes
                   for b in node["blockedBy"]["nodes"] if b["number"] in kept)
    issues.sort(key=lambda i: i["n"])
    return {"issues": issues, "edges": edges}


class ShortNames(People):
    """Short display names ("Arif", "Talha T.") from members.json, by GitHub login."""

    def short(self, login):
        name = self.by_key.get(login.strip().lower())  # GitHub login or one of its aliases
        for m in self.members:
            if m["name"] == name:
                return m.get("short") or m["name"]
        return "@" + login

    def proposed(self, body):
        """Short names in the "Proposed owner:" line, up to the first "(" or ";" (later names only review)."""
        m = PROPOSED.search(body)
        if not m:
            return []
        words = set(re.findall(r"\w+", m.group(1).lower()))
        return [s for s in (mb.get("short") or mb["name"] for mb in self.members)
                if s.split()[0].lower() in words]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default="site/plan/data.json")
    ap.add_argument("--members", default=os.path.join(HERE, "members.json"))
    args = ap.parse_args()

    repo, token = os.environ.get("GITHUB_REPOSITORY", ""), os.environ.get("GITHUB_TOKEN", "")
    if not (repo and token):
        sys.exit("collect_plan.py needs GITHUB_REPOSITORY and GITHUB_TOKEN")
    with open(args.members, encoding="utf-8") as f:
        people = ShortNames(json.load(f).get("members", []))

    try:
        nodes = fetch_issues(repo, token)
    except (urllib.error.URLError, RuntimeError) as e:
        sys.exit(f"Could not read issues from GitHub: {e}")

    plan = build_plan(nodes, people, repo)
    plan["repo"] = repo
    plan["generated_at"] = dt.datetime.now(dt.timezone.utc).isoformat(timespec="seconds")
    os.makedirs(os.path.dirname(args.out) or ".", exist_ok=True)
    with open(args.out, "w", encoding="utf-8") as f:
        json.dump(plan, f, ensure_ascii=False, separators=(",", ":"))
    print(f"{len(plan['issues'])} issues, {len(plan['edges'])} links -> {args.out}")


if __name__ == "__main__":
    main()
