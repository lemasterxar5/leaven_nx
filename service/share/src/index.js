// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// Where the overlay's "Share my settings" sends a profile, and where the
// overlay and the app read those there are. A console has no GitHub account,
// and a key inside the overlay would be anyone's: this keeps the key (the
// secret GITHUB_TOKEN, which can only write issues in this one repository) and
// opens an issue with what arrives. The workflow community.yml puts it in the
// list, in the branch "community", and closes the issue.
//
// POST /share answers 201 when it was sent, 400 for what is not a profile, 429
// when there have been too many, and 502 when GitHub does not take it.
//
// GET /index.json and /games/<title id>.json are the branch's lists of now,
// with the profiles on their way to them: each one is there from the moment it
// is shared. Those are the issues still open, and what was shared in the last
// minutes, which GitHub takes some seconds to list. The branch's own files can
// be five minutes old where GitHub gives them to anyone.

const MOST_BYTES = 4096;
const MOST_A_DAY_EACH = 10; // from one connection
const MOST_A_DAY = 100; // from everyone

const answer = (status, text) =>
    new Response(JSON.stringify({ message: text }) + "\n", { status, headers: { "content-type": "application/json" } });

const LIST = "community"; // the branch
const KEPT_FOR = 3 * 60 * 1000; // what was just shared: the workflow takes half a minute

const whole = (value, most) => Number.isInteger(value) && value >= 0 && value <= most;

/** What the issue will have, or null. scripts/community-profiles.py looks at each setting. */
export function profileOf(text) {
    let sent;
    try {
        sent = JSON.parse(text);
    } catch {
        return null;
    }
    if (sent === null || typeof sent !== "object" || sent.format !== 1) {
        return null;
    }
    const { game, name, version, settings, docked, real, made, cost_us, gpu_mhz } = sent;
    const right =
        /^01[0-9A-F]{14}$/.test(game) &&
        typeof name === "string" &&
        /^[0-9]{1,3}(\.[0-9]{1,3}){1,2}$/.test(version) &&
        typeof settings === "string" &&
        settings.length <= 1500 &&
        /^[a-z0-9_]{1,32}=[a-z0-9_.-]{1,32}( [a-z0-9_]{1,32}=[a-z0-9_.-]{1,32})*$/.test(settings) &&
        typeof docked === "boolean" &&
        whole(real, 2400) &&
        real > 0 &&
        whole(made, 2400) &&
        whole(cost_us, 1e6) &&
        whole(gpu_mhz, 5000);
    if (!right) {
        return null;
    }
    // Only letters, numbers and what the names of games have: nothing that
    // GitHub reads as a link, a mention or the end of the block it goes in.
    const clean = [...name.replace(/[^\p{L}\p{M}\p{N} .,:;'’!?&+()™®°·・ー～\-]/gu, " ").replace(/\s+/g, " ").trim()].slice(0, 60).join("");
    return { game, name: clean || game, version, settings, docked, real, made, cost_us, gpu_mhz };
}

export function issueOf(profile) {
    const fps = (tenths) => (tenths / 10).toFixed(1);
    const rate = profile.made ? `${fps(profile.real)} + ${fps(profile.made)}` : fps(profile.real);
    return {
        title: `Profile: ${profile.name}`,
        labels: ["profile"],
        body: [
            "**This profile is in the list already, as Unverified.** Nobody has to accept it.",
            "",
            "To verify it, put the label `profile-ok` on it. To take it out of the list, `profile-remove`. That works with the issue closed too.",
            "",
            "| | |",
            "|---|---|",
            `| Frames a second | ${rate} |`,
            `| Where | ${profile.docked ? "On the TV" : "Handheld"} |`,
            `| GPU | ${profile.gpu_mhz || "?"} MHz, ${(profile.cost_us / 1000).toFixed(2)} ms of it for the plugin |`,
            `| leaven_nx | ${profile.version} |`,
            "",
            "```json",
            JSON.stringify(profile),
            "```",
        ].join("\n"),
    };
}

// The same connection in the same day, and nothing that says which one it is.
async function connectionOf(request, env, day) {
    const key = await crypto.subtle.importKey("raw", new TextEncoder().encode(env.GITHUB_TOKEN), { name: "HMAC", hash: "SHA-256" }, false, ["sign"]);
    const from = request.headers.get("cf-connecting-ip") || "";
    const signed = await crypto.subtle.sign("HMAC", key, new TextEncoder().encode(`${day} ${from}`));
    return [...new Uint8Array(signed).slice(0, 12)].map((byte) => byte.toString(16).padStart(2, "0")).join("");
}

function github(env, path, options = {}) {
    return fetch(`https://api.github.com/repos/${env.REPOSITORY}/${path}`, {
        ...options,
        cache: "no-store",
        headers: {
            accept: "application/vnd.github+json",
            authorization: `Bearer ${env.GITHUB_TOKEN}`,
            "content-type": "application/json",
            "user-agent": "leaven_nx-share",
            "x-github-api-version": "2022-11-28",
            ...options.headers,
        },
    });
}

// What GitHub said last of each thing. Asking whether it is still so does not
// count among the questions a key can make in an hour.
const said = new Map();

/** The text of now, or null when there is no such thing. */
async function latest(env, path, accept = "application/vnd.github+json") {
    const before = said.get(path);
    const now = await github(env, path, { headers: before ? { accept, "if-none-match": before.etag } : { accept } });
    if (now.status === 304 && before) {
        return before.text;
    }
    if (now.status === 404) {
        return null;
    }
    if (!now.ok) {
        throw new Error(`GitHub answers ${now.status}`);
    }
    const text = await now.text();
    if (said.size >= 200) {
        said.clear();
    }
    said.set(path, { etag: now.headers.get("etag") || "", text });
    return text;
}

/** The list's entry of an issue this service opened, as scripts/community-profiles.py writes it, or null. */
export function entryOf(issue) {
    const block = /^```json\n(.*)\n```$/m.exec((issue.body || "").replaceAll("\r\n", "\n"));
    let sent = null;
    try {
        sent = block && profileOf(JSON.stringify({ format: 1, ...JSON.parse(block[1]) }));
    } catch {
        return null;
    }
    if (!sent || (issue.labels || []).some((label) => label.name === "profile-remove")) {
        return null;
    }
    return { number: issue.number, date: issue.created_at.slice(0, 10), verified: "", ...sent };
}

/** What was shared in the last minutes: one for everyone, and always of now. */
export class Recent {
    constructor(state) {
        this.storage = state.storage;
    }

    async fetch(request) {
        const now = Date.now();
        const kept = ((await this.storage.get("shared")) || []).filter((one) => one.until > now);
        if (request.method === "POST") {
            kept.push({ until: now + KEPT_FOR, entry: await request.json() });
            await this.storage.put("shared", kept);
        }
        return Response.json(kept.map((one) => one.entry));
    }
}

// Without it GitHub's own is enough, some seconds later.
async function recent(env, entry) {
    try {
        const options = entry ? { method: "POST", body: JSON.stringify(entry) } : {};
        return await (await env.RECENT.get(env.RECENT.idFromName("all")).fetch("https://recent/", options)).json();
    } catch {
        return [];
    }
}

/** The list with the profiles that are on their way to it, the oldest first. */
export function withNew(text, entries, game) {
    const list = text === null ? { format: 1, old_before: "", profiles: [] } : JSON.parse(text);
    const like = (a, b) => a.number === b.number || (a.game === b.game && a.docked === b.docked && a.settings === b.settings);
    for (const entry of entries.toSorted((a, b) => a.number - b.number)) {
        if ((!game || entry.game === game) && !list.profiles.some((other) => like(other, entry))) {
            list.profiles.push(entry);
        }
    }
    return list;
}

async function listed(env, file, game) {
    // The issues first: the workflow closes one after its profile is in the
    // list, and the other way around it could be in neither.
    const owner = env.REPOSITORY.split("/")[0];
    const [open, shared] = await Promise.all([
        latest(env, `issues?labels=profile&state=open&creator=${owner}&sort=created&per_page=30`),
        recent(env),
    ]);
    const entries = [...JSON.parse(open || "[]").map(entryOf).filter(Boolean), ...shared];
    const text = await latest(env, `contents/${file}?ref=${LIST}`, "application/vnd.github.raw+json");
    return entries.length || text === null ? JSON.stringify(withNew(text, entries, game)) : text;
}

export default {
    async fetch(request, env) {
        const path = new URL(request.url).pathname;
        const file = request.method === "GET" && /^\/(index|games\/(01[0-9A-F]{14}))\.json$/.exec(path);
        if (!file && (path !== "/share" || request.method !== "POST")) {
            return answer(404, "There is nothing here. Profiles are shared from leaven_nx's overlay.");
        }
        if (!env.GITHUB_TOKEN) {
            return answer(502, "The service has no key yet.");
        }
        if (file) {
            if (!(await env.LOOKS.limit({ key: await connectionOf(request, env, "looks") })).success) {
                return answer(429, "Too many at once. Try again in a minute.");
            }
            try {
                return new Response(await listed(env, path.slice(1), file[2]), {
                    headers: { "content-type": "application/json", "cache-control": "no-store" },
                });
            } catch {
                return answer(502, "GitHub does not answer.");
            }
        }
        if (Number(request.headers.get("content-length") || MOST_BYTES + 1) > MOST_BYTES) {
            return answer(400, "This is not a profile.");
        }
        const text = await request.text();
        const profile = text.length <= MOST_BYTES ? profileOf(text) : null;
        if (!profile) {
            return answer(400, "This is not a profile.");
        }

        const day = new Date().toISOString().slice(0, 10);
        const connection = await connectionOf(request, env, day);
        if (!(await env.BURST.limit({ key: connection })).success) {
            return answer(429, "Too many at once. Try again in a minute.");
        }
        const sent = Number((await env.COUNTS.get(connection)) || 0);
        if (sent >= MOST_A_DAY_EACH) {
            return answer(429, "Too many today. Try again tomorrow.");
        }
        const since = new Date(Date.now() - 24 * 3600 * 1000);
        const last = await github(env, `issues?labels=profile&state=all&sort=created&per_page=${MOST_A_DAY}`);
        if (!last.ok) {
            return answer(502, "GitHub does not answer.");
        }
        const today = (await last.json()).filter((issue) => new Date(issue.created_at) > since);
        if (today.length >= MOST_A_DAY) {
            return answer(429, "Too many today. Try again tomorrow.");
        }

        const issue = issueOf(profile);
        const made = await github(env, "issues", { method: "POST", body: JSON.stringify(issue) });
        if (made.status !== 201) {
            return answer(502, "GitHub did not take it.");
        }
        await env.COUNTS.put(connection, String(sent + 1), { expirationTtl: 26 * 3600 });
        const { number, created_at } = await made.json();
        await recent(env, entryOf({ number, created_at, body: issue.body }));
        return new Response(JSON.stringify({ message: "Sent.", number }) + "\n", { status: 201, headers: { "content-type": "application/json" } });
    },
};
