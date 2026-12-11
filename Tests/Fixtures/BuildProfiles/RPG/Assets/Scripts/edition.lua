return {
    on_start = function(self, ctx)
        local prefab = "Assets/Prefabs/" .. "barricade.prefab"
        local placed, reason = ctx.world.spawn(prefab, "dynamic-barricade", 224, 96)
        assert(placed, reason)
        local demo = ctx.buildFlags.DEMO
        return {game={edition=demo == nil and "legacy" or (demo and "demo" or "full")}}
    end,
    on_event = function(self, ctx, event)
        if event == "continue" and ctx.buildFlags.DEMO == false then
            return {load_scene="full"}
        end
    end
}
