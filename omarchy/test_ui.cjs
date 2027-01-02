// Exercise the actual WebKit page with a deterministic, offline host.
const { chromium } = require("playwright-core");
const assert = require("node:assert/strict");
const path = require("node:path");
const assets = {
  "focus.js": "focus.js",
  "suite.html":"suite.html", "suite.js":"suite.js", "suite.css":"suite.css",
  "marked.umd.js": "node_modules/marked/lib/marked.umd.js",
  "purify.min.js": "node_modules/dompurify/dist/purify.min.js",
  "chat.css": "chat.css",
  "index.html": "index.html",
  "chat.js": "chat.js",
  "preferences.js": "preferences.js",
};
(async () => {
  const browser = await chromium.launch({
    executablePath: process.env.CHROMIUM || "/usr/bin/chromium",
  });
  try {
    const errors = [];
    const page = await browser.newPage({
      viewport: { width: 800, height: 574 },
    });
    page.setDefaultTimeout(3500);
    page.on("pageerror", (e) => errors.push(e.message));
    await page.route("**/*", (route) => {
      const url = new URL(route.request().url());
      const file = assets[url.pathname.slice(1)];
      if (url.hostname !== "pulse.test" || !file) return route.abort();
      return route.fulfill({ path: path.join(__dirname, file) });
    });
    await page.addInitScript(() => {
      window.sent = [];
      window.webkit = {
        messageHandlers: {
          pulse: { postMessage: (s) => sent.push(JSON.parse(s)) },
        },
      };
    });
    const receive = (data) => page.evaluate((d) => window.receive(d), data);
    const events = (action) =>
      page.evaluate((a) => window.sent.filter((e) => e.action === a), action);
    const enter = async (text) => {
      const input = page.locator("#input");
      await input.fill(text);
      await input.press("Enter");
    };
    await page.goto("https://pulse.test/suite.html");
    const backgrounds = {title:"Backgrounds", grid:true, rows:["a","b","c"].map(preview =>
      ({preview, filename:preview+".webp", title:"Wallpaper "+preview, action:{op:"apply"}}))};
    await receive({route:"appearance.background", view:backgrounds});
    const requests = await events("preview");
    assert.equal(requests.length, 2);
    await page.keyboard.press("Tab");
    const first = page.locator(".preview").first();
    const frame = await first.boundingBox();
    await receive({preview:"a", generation:requests[0].generation, image:""});
    assert.equal((await events("preview")).length, 3);
    assert.equal(await first.textContent(), "Preview unavailable");
    assert.deepEqual(await first.boundingBox(),frame);
    assert.equal(await page.locator(".entry.current :focus strong").textContent(),"Wallpaper a");
    await receive({route:"appearance.background", view:backgrounds});
    await receive({preview:"b", generation:requests[1].generation, image:""});
    assert.equal(await page.locator('.preview[aria-busy=true]').count(),3);
    await page.locator("#find").fill("c.webp");
    assert.equal(await page.locator(".entry:visible strong").textContent(),"Wallpaper c");
    const themes = {
      title: "Themes", grid: true,
      rows: Array.from({length: 24}, (_, i) => ({
        title: "Theme " + i,
        action: {label: "Apply", op: "apply", data: {i}, confirm: "Apply theme?"}
      }))
    };
    for (const width of [900, 620, 390]) {
      await page.goto("https://pulse.test/suite.html");
      await page.setViewportSize({width, height: 500});
      await receive({route:"appearance.theme",view:themes,replace:true});
      const columns = await page.locator(".grid").evaluate(el => getComputedStyle(el).gridTemplateColumns.split(" ").length);
      const key = k => page.keyboard.press(k);
      await key("Tab");
      await key("ArrowDown");
      assert.equal(await page.locator(".entry.current :focus strong").textContent(), "Theme " + columns);
      for (let n=0;n<12;n++) await key("Tab");
      await key("Shift+Tab");
      const chosen = columns + 11;
      const card = page.locator(".entry.current");
      assert.equal(await card.locator(":focus strong").textContent(), "Theme " + chosen);
      assert(await card.evaluate(el => {
        const box=el.getBoundingClientRect(), frame=document.querySelector("#tools").getBoundingClientRect();
        return box.top>=frame.top-1 && box.bottom<=frame.bottom+1;
      }));
      await key("Enter");
      assert(await page.locator("#cancel:focus").count());
      await key("Shift+Tab");
      assert(await page.locator("#apply:focus").count());
      await key("Tab");
      await key("Escape");
      assert.equal(await card.locator(":focus strong").textContent(), "Theme " + chosen);
      assert.equal((await events("run")).length,0);
    }
    await page.setViewportSize({width:800,height:574});
    await page.goto("https://pulse.test/suite.html");
    await receive({start:"home"});
    assert.equal((await events("run")).at(-1).route,"home");
    await receive({id:1,route:"home",view:{title:"All tools",rows:[{title:"Keys",action:{route:"ai"}}]}});
    await page.fill("#find","Keys");
    await page.keyboard.press("Enter");
    assert.equal((await events("run")).at(-1).route,"ai");
    await receive({id:2,route:"ai",view:{title:"Keys",fields:[{key:"secret",label:"Key",type:"password"}],actions:[{label:"Save",op:"save",confirm:"Save?"}]}});
    await page.fill("[data-field]", "fake-key");
    await page.click("text=Save");
    assert.equal((await events("run")).length,2);
    await page.keyboard.press("Escape");
    assert.equal((await events("run")).length,2);
    await page.click("#home");
    assert.deepEqual((await events("run")).at(-1).data,{});
    await receive({id:3,route:"home",view:{title:"Review",actions:[{label:"Apply",op:"apply",confirm:"Apply this?"}]}});
    await page.click("#tools button");
    await page.click("#apply");
    assert.equal((await events("run")).at(-1).op,"apply");
    await receive({id:4,error:"Unavailable"});
    assert.equal(await page.textContent("#feedback"),"Unavailable");
    await page.keyboard.press("Escape");
    assert.equal(await page.inputValue("[data-field]"),"");
    await page.goto("https://pulse.test/index.html");
    await receive({
      chats: [],
      signed: false,
      preferences: { commands: [], memoryEnabled: true },
    });
    for (const width of [760, 390, 320]) {
      await page.setViewportSize({ width, height: 116 });
      assert(await page.locator("#tools").evaluate(n => n.scrollWidth <= n.clientWidth));
      assert(await page.locator("#input").isVisible());
      assert(await page.locator("#actions").isVisible());
    }
    await page.setViewportSize({width:760,height:500});
    await page.keyboard.press("Control+k");
    const search = page.locator("#popover .popover-search");
    const top = (await search.boundingBox()).y;
    await page.keyboard.press("ArrowDown");
    const highlighted = await page.locator("#popover [aria-selected=true]").textContent();
    await page.keyboard.press("Tab");
    assert.equal(await page.locator("#popover :focus").textContent(), highlighted);
    for (let i = 0; i < 11; i++) await page.keyboard.press("Tab");
    assert.equal(await page.locator("#popover [aria-selected=true]:focus").count(),1);
    await page.keyboard.press("ArrowDown");
    assert.equal(await page.locator("#popover [aria-selected=true]:focus").count(),1);
    assert.equal((await search.boundingBox()).y,top);
    assert.equal(await page.locator("#popover").evaluate(el=>el.scrollTop),0);
    await page.keyboard.press("Escape");
    await page.keyboard.press("Control+h");
    assert(await page.locator("#filter").isVisible());
    await page.keyboard.press("Control+h");
    assert(await page.locator("#sidebar").isHidden());
    await page.click("#account");
    await page.getByText("Use device code").click();
    await page.getByRole("button", {name:"Cancel", exact: true}).click();
    await receive({ stopped: true });
    assert(await page.getByText("Use device code").isVisible());
    await receive({ signed: true });
    await enter("first");
    await page.click("#account");
    assert(await page.getByText("Sign out").isDisabled());
    await page.keyboard.press("Escape");
    await receive({ error: "offline" });
    await enter("second");
    assert.deepEqual((await events("ask")).at(-1).messages, [
      { role: "user", content: "second" },
    ]);
    await receive({ stopped: true });
    await enter("third");
    assert.equal((await events("ask")).at(-1).messages.length, 1);
    await enter("fourth");
    await receive({ delta: "part" });
    await receive({ reply: "complete" });
    assert.deepEqual(
      (await events("ask")).at(-1).messages.map((m) => m.role),
      ["user", "assistant", "user"],
    );
    await receive({ reply: "ok" });
    for (const width of [800, 390]) {
      await page.setViewportSize({ width, height: 574 });
      const prompt = await page.locator(".user-text").last().boundingBox();
      const answer = await page.locator(".markdown").last().boundingBox();
      assert(prompt.x > width / 2 && answer.x < width / 2);
      assert(await page.locator("#main").evaluate(el => el.scrollWidth <= el.clientWidth));
    }
    await page.setViewportSize({ width: 800, height: 574 });
    await page.click("#new");
    await page.click("#private");
    await enter("private fixture");
    await receive({ reply: "private response" });
    assert(!JSON.stringify(await events("save")).includes("private fixture"));
    assert.equal((await events("ask")).at(-1).memory, false);
    await page.fill("#input", "unsent");
    await page.click("#new");
    await page.click("#actions");
    await page.getByText("Restore previous draft", { exact: true }).click();
    assert.equal(await page.inputValue("#input"), "unsent");
    await page.keyboard.press("Control+Shift+v");
    const { ticket } = (await events("context")).at(-1);
    assert(ticket);
    await page.click("#new");
    await receive({
      ticket,
      context: { name: "Selection", text: "from old chat" },
    });
    await enter("different chat");
    assert(
      !JSON.stringify((await events("ask")).at(-1)).includes("from old chat"),
    );
    await receive({ reply: "answer" });
    await page.fill("#input", "keep this");
    await page.keyboard.press("Control+Shift+v");
    const marker = (await events("context")).at(-1).ticket;
    await receive({
      compose: { ticket: marker, inline: true, text: "Review", paste: true },
    });
    assert.equal(await page.inputValue("#input"), "Review\nkeep this");
    await page.press("#input", "Enter");
    await receive({ reply: "paste result" });
    assert(await page.getByText("Confirm paste").isVisible());
    assert.equal((await events("paste")).length, 0);
    await page.getByText("Confirm paste").click();
    assert.equal((await events("paste")).at(-1).text, "paste result");
    await page.keyboard.press("Escape");
    await page.click("#new");
    await enter("Compare this answer");
    await receive({ reply: "Original result\n\n\x60\x60\x60python\nprint(1)\n\x60\x60\x60" });
    await page.getByRole("button", { name: "Collapse code" }).click();
    assert(await page.locator(".code-block pre").isHidden());
    await page.getByRole("button", { name: "Expand code" }).click();
    await page.getByRole("button", { name: "Save snippet", exact: true }).first().click();
    await page.getByRole("textbox", { name: "Snippet name" }).fill("Example code");
    await page.locator("#popover").getByRole("button", { name: "Save snippet", exact: true }).click();
    await page.keyboard.press("Control+f");
    await page.getByRole("searchbox", { name: "Find in conversation" }).fill("Original");
    assert.equal(await page.locator("#match-count").textContent(), "1 of 1");
    await page.click("#close-search");
    const copyCode = page.getByRole("button", { name: "Copy code" });
    await copyCode.click();
    assert.equal(await copyCode.getAttribute("title"), "Copied");
    assert.equal(await copyCode.locator("svg path").count(), 1);
    await page.getByRole("button", { name: "More answer actions" }).click();
    await page.getByRole("option", { name: "Regenerate with model" }).click();
    await receive({ models: [{ id: "local", label: "Local model" }], provider: "codex" });
    await page.locator("#popover").getByRole("button", { name: "Ollama" }).click();
    await receive({ models: [{ id: "local", label: "Local model" }], provider: "ollama" });
    await page.locator("#popover").getByRole("button", { name: "Local model" }).click();
    assert.equal((await events("ask")).at(-1).provider, "ollama");
    assert.equal((await events("ask")).at(-1).model, "local");
    await receive({ reply: "Alternative result" });
    await page.getByRole("button", { name: "Compare", exact: true }).click();
    assert(await page.getByText("Original result", { exact: false }).last().isVisible());
    assert(await page.getByText("Alternative result", { exact: false }).last().isVisible());
    await page.keyboard.press("Escape");
    await page.click("#history");
    await page.getByRole("button", { name: "Chat options" }).first().click();
    await page.getByRole("option", { name: "Move to folder or tag" }).click();
    await page.getByLabel("Folder", { exact: true }).fill("Research");
    await page.getByRole("textbox", { name: "Tags, separated by commas" }).fill("draft, review");
    await page.locator("#popover").getByRole("button", { name: "Save" }).click();
    await page.getByRole("button", { name: "Chat options" }).first().click();
    await page.getByRole("option", { name: "Archive chat" }).click();
    await page.click("#history-filter");
    await page.getByRole("option", { name: "Archived" }).click();
    await page.getByRole("button", { name: "Chat options" }).first().click();
    await page.getByRole("option", { name: "Export chat" }).click();
    assert((await events("exportChat")).at(-1).text.includes("Alternative result"));
    const saved = (await events("save")).at(-1).chats;
    assert(saved.some((c) => c.archived && c.folder === "Research" && c.tags.includes("review")));
    assert(saved.some((c) => c.messages.some((m) => m.content.includes("Original result"))));
    await receive({ resumeId: saved.find((c) => c.archived).id, popped: true });
    assert(await page.locator("body").evaluate((el) => el.classList.contains("popped")));
    await page.click("#actions");
    await page.getByRole("option", { name: "Settings" }).click();
    await page.getByRole("button", { name: "Presets", exact: true }).click();
    await page.getByRole("button", { name: "New preset" }).click();
    await page.getByRole("textbox", { name: "Name", exact: true }).fill("Review");
    await page.getByRole("textbox", { name: "Instructions" }).fill("Review carefully.");
    await page.getByRole("button", { name: "Save", exact: true }).click();
    assert((await events("preferences")).at(-1).preferences.presets.some((p) => p.instructions === "Review carefully."));
    await page.click("#actions");
    await page.getByRole("option", { name: "Chat presets" }).click();
    await page.getByRole("option", { name: "Review" }).click();
    await enter("Review this");
    assert.equal((await events("ask")).at(-1).instructions, "Review carefully.");
    await receive({ reply: "Reviewed" });
    await page.getByRole("button", { name: "Edit", exact: true }).first().click();
    await page.locator("#input").fill("Edited question");
    await page.locator("#input").press("Enter");
    await receive({ reply: "Edited answer" });
    const branches = (await events("save")).at(-1).chats;
    assert(branches.some((c) => c.messages.some((m) => m.content === "Edited question")));
    assert(branches.some((c) => c.messages.some((m) => m.content === "Compare this answer")));
    await page.goto("https://pulse.test/index.html");
    await receive({ signed: true, chats: [], preferences: { provider: "codex" } });
    await enter("poing");
    for (const width of [760, 390, 320]) {
      await page.setViewportSize({ width, height: 500 });
      const status = await page.locator("#main [role=status]").boundingBox();
      const prompt = await page.locator(".user-text").boundingBox();
      const composer = await page.locator("#composer").boundingBox();
      assert(status.y > prompt.y && status.y - prompt.y - prompt.height < 25);
      assert(composer.y - status.y - status.height < 30);
    }
    const transcript = page.locator("#main");
    const longReply = "A long response.\n\n".repeat(50);
    await receive({ delta: longReply });
    await page.locator("#main [role=status]").waitFor({ state: "detached" });
    assert(await transcript.evaluate(n => n.scrollHeight > n.clientHeight &&
      n.scrollHeight - n.scrollTop - n.clientHeight < 2));
    await transcript.evaluate(n => n.scrollTop = 0);
    await receive({ delta: "Final line" });
    await page.getByText("Final line", { exact: true }).waitFor({ state: "attached" });
    assert.equal(await transcript.evaluate(n => n.scrollTop), 0);
    await receive({ reply: longReply + "Final line" });
    assert.equal(await transcript.evaluate(n => n.scrollTop), 0);
    assert.deepEqual(errors, []);
    console.log(
      "Passed auth, recovery, queue, privacy, drafts, commands, branches, search, history, export and presets",
    );
  } finally {
    await browser.close();
  }
})().catch((e) => {
  console.error(e);
  process.exitCode = 1;
});
