local workshop = {}

function workshop:on_start(context)
    context.events.on("shape-stone")
    context.events.on("polish-stone")
    context.events.on("assemble-workpiece")
    context.events.on("stone-ready")
    context.events.on("workshop-key")
end

function workshop:on_load(context)
    if context.scene.stone_stage == "settling" then
        context.animation.play("stone", "settling")
    end
end

local function apply_work(context, changes)
    changes.steps = context.scene.steps + 1
    changes.energy = context.scene.energy - 1
    return {scene = changes}
end

function workshop:on_event(context, event)
    if event == "shape-stone" and context.scene.stone_stage == "rough" then
        if context.scene.stone_hits == 2 then
            context.animation.play("stone", "settling")
            return apply_work(context, {stone_hits = 3, stone_stage = "settling"})
        end
        return apply_work(context, {stone_hits = context.scene.stone_hits + 1})
    elseif event == "stone-ready" and context.scene.stone_stage == "settling" then
        return {scene = {stone_stage = "polishing"}}
    elseif event == "polish-stone" and context.scene.stone_stage == "polishing" then
        return apply_work(context, {polished = true, stone_stage = "finished", notice = "Stone finished."})
    elseif event == "assemble-workpiece" then
        return apply_work(context, {assembled = context.scene.assembled + 1})
    elseif event == "workshop-key" then
        if context.scene.picked then return end
        if context.inventory.add("workshop-bag", "polishing-cloth", 1) then
            return {scene = {picked = true, notice = "Picked up a polishing cloth."}}
        end
    end
end

return workshop
