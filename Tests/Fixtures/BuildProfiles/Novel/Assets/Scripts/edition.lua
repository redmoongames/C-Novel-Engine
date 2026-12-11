return {
    on_start = function(self, ctx)
        local demo = ctx.buildFlags.DEMO
        return {game={edition=demo == nil and "legacy" or (demo and "demo" or "full")}}
    end
}
