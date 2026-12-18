import sys,cairo
a=cairo.ImageSurface.create_from_png(sys.argv[1]); b=cairo.ImageSurface.create_from_png(sys.argv[2])
if (a.get_width(),a.get_height())!=(b.get_width(),b.get_height()): print(sys.argv[2],"size differs"); sys.exit()
da,db=bytes(a.get_data()),bytes(b.get_data())
print(sys.argv[2].rsplit('/',1)[1], "identical" if da==db else "DIFFERS (%d bytes)" % sum(1 for x,y in zip(da,db) if x!=y))
