// Exercises the actual published Hazel managed API in native embedding tests.
using System;
namespace Migration {
    public class SolarProbe : Hazel.Entity {
        public int Result;
        void OnCreate() {
            try {
                if (Hazel.Scene.SolarTime != 6.25 || !Hazel.Scene.DaylightPaused) return;
            } catch (InvalidOperationException) { Result = -1; return; }

            Hazel.Scene.SolarTime = -23.75;
            Hazel.Scene.DaylightRate = -120;
            Hazel.Scene.DaylightHaze = 1.75f;
            Hazel.Scene.DaylightPaused = false;
            try { Hazel.Scene.SolarTime = double.NaN; return; } catch (ArgumentException) { }
            try { Hazel.Scene.DaylightHaze = 4; return; } catch (ArgumentException) { }
            try { Hazel.Scene.DaylightRate = 241; return; } catch (ArgumentException) { }
            if (Hazel.Scene.SolarTime == .25 && Hazel.Scene.DaylightRate == -120 &&
                Hazel.Scene.DaylightHaze == 1.75f && !Hazel.Scene.DaylightPaused) Result = 1;
        }
        void OnUpdate(float dt) {
            if (Result != 1) return;
            Hazel.Scene.DaylightPaused = true;
            Result = 2;
        }
    }
    public class InitialAudioProbe : Hazel.Entity {
        public int Starts;
        void OnCreate() {
            if (GetComponent<Hazel.AudioSourceComponent>().Play()) ++Starts;
        }
    }
    public class ScreenRetiringProbe : Hazel.Entity {
        public Hazel.Entity Target;
        void OnUpdate(float dt){Target.GetComponent<Hazel.UICanvasComponent>().Open();Destroy();}
    }
    public class ScreenOtherProbe : Hazel.Entity {
        public int Stolen;
        void OnUpdate(float dt){Hazel.UIEvent value;while(Hazel.GameUI.TryConsumeEvent(out value))++Stolen;Hazel.Entity source;string name;while(Hazel.GameUI.TryConsumeAction(out source,out name))++Stolen;}
    }
    public class Probe : Hazel.Entity {
        public float Speed = 2.5f;
        public char Character = '\u00e9';
        public ulong Unsigned = 0xfedcba9876543210UL;
        public Hazel.Vector3 Position = new Hazel.Vector3(1, 2, 3);
        public float Evaluate(float timestep) {
            Position = Position + new Hazel.Vector3(Speed * timestep);
            return Position.X + Position.Y + Position.Z;
        }
        public static int VerifyLayout() {
            var value = new Probe();
            GC.Collect();
            return value.Speed == 2.5f && value.Character == 0xe9 && value.Unsigned == 0xfedcba9876543210UL
                ? (int)value.Evaluate(2) : -1;
        }
        public static int VerifyWorkerGuard() {
            var value = new Probe();
            bool rejected = false;
            var thread = new System.Threading.Thread(() => {
                try { _ = value.IsValid; }
                catch (InvalidOperationException e) { rejected = e.Message.Contains("scene thread"); }
            });
            thread.Start();
            thread.Join();
            return rejected ? 1 : 0;
        }
        public static void Retain() { AppDomain.CurrentDomain.ProcessExit += OnExit; }
        static void OnExit(object sender, EventArgs args) { }
        public static void ThrowManaged() { throw new InvalidOperationException("Managed fixture exception"); }
    }
    public class SceneProbe : Hazel.Entity {
        public float Speed = 2.5f;
        public double Precise = 1.25;
        public bool Enabled = true;
        public char Character = '\u03bb';
        public sbyte SignedByte = -12;
        public byte UnsignedByte = 250;
        public short SignedShort = -1234;
        public ushort UnsignedShort = 60000;
        public int SignedInt = -123456;
        public uint UnsignedInt = 4000000000U;
        public long SignedLong = -1234567890123L;
        public ulong UnsignedLong = 0xfedcba9876543210UL;
        public Hazel.Vector2 Pair = new Hazel.Vector2(2, 3);
        public Hazel.Vector3 Position = new Hazel.Vector3(1, 2, 3);
        public Hazel.Vector4 Color = new Hazel.Vector4(1, 2, 3, 4);
        public Hazel.Entity Target;
        public int Creates;
        public int Updates;
        public bool HasTransform;
        public bool HasBody;
        public bool HasText;
        public bool MissingInstanceIsNull;
        public void ObserveUnscriptedTarget() { MissingInstanceIsNull = Target.As<SceneProbe>() == null; }
        protected int ProtectedField = 17;
        private int PrivateField = 19;
        public int ReadPrivate() => PrivateField;
        public static int StaticField = 23;
        void OnCreate() {
            Creates++;
            var original = Hazel.ViewOptions.Read(out _);
            var changed = original;
            changed.RenderScalePercent = 72;
            changed.Apply();
            if (Hazel.ViewOptions.Read(out _).RenderScalePercent != 72)
                throw new Exception("Runtime render scale did not round-trip");
            changed.RenderScalePercent = 49;
            bool rejected = false;
            try { changed.Apply(); } catch (Exception) { rejected = true; }
            if (!rejected || Hazel.ViewOptions.Read(out _).RenderScalePercent != 72)
                throw new Exception("Invalid render scale changed the scene");
            original.Apply();
            HasTransform = HasComponent<Hazel.TransformComponent>();
            HasBody = HasComponent<Hazel.Rigidbody2DComponent>();
            HasText = HasComponent<Hazel.TextComponent>();
            if (HasBody) GetComponent<Hazel.Rigidbody2DComponent>().ApplyLinearImpulse(new Hazel.Vector2(1, 0), true);
        }
        void OnUpdate(float timestep) {
            Updates++;
            if (!HasBody) Translation = Translation + new Hazel.Vector3(Speed * timestep, 0, 0);
        }
    }
    // Local regression fixture for the actual public component/internal-call API.
    public class ComponentProbe : Hazel.Entity {
        public bool Passed;
        void OnCreate() {
            var transform = GetComponent<Hazel.TransformComponent>();
            transform.Translation = new Hazel.Vector3(3, 4, 0);
            if (transform.Translation.X != 3 || transform.Translation.Y != 4) throw new Exception("Transform calls");
            var text = GetComponent<Hazel.TextComponent>();
            text.Text = "Hazel é λ";
            text.Color = new Hazel.Vector4(0.1f, 0.2f, 0.3f, 0.4f);
            text.Kerning = 0.25f; text.LineSpacing = 0.5f;
            if (text.Text != "Hazel é λ" || text.Color.W != 0.4f || text.Kerning != 0.25f || text.LineSpacing != 0.5f) throw new Exception("Text calls");
            var body = GetComponent<Hazel.Rigidbody2DComponent>();
            foreach (var type in new[] { Hazel.Rigidbody2DComponent.BodyType.Static, Hazel.Rigidbody2DComponent.BodyType.Kinematic, Hazel.Rigidbody2DComponent.BodyType.Dynamic }) {
                body.Type = type; if (body.Type != type) throw new Exception("Body type calls");
            }
            body.ApplyLinearImpulse(new Hazel.Vector2(1, 0), new Hazel.Vector2(0, 0), true);
            body.ApplyLinearImpulse(new Hazel.Vector2(1, 0), true);
            if (body.LinearVelocity.X <= 0) throw new Exception("Velocity/impulse calls");
            Hazel.Input.IsKeyDown(Hazel.KeyCode.Space);
            if (FindEntityByName("Player") == null || FindEntityByName("Missing") != null) throw new Exception("Entity calls");
            Passed = true;
        }
    }
}

namespace Migration {
    public class TransitionOnCreate : Hazel.Entity {
        public int Creates;
        void OnCreate() { Creates++; Hazel.Scene.LoadScene("Scenes/Target.hazel"); }
    }
    public class TransitionOnUpdate : Hazel.Entity {
        public int Updates;
        void OnUpdate(float timestep) {
            Updates++;
            Hazel.Scene.LoadScene("Scenes/Target.hazel");
            Hazel.Scene.LoadScene("Scenes/Conflicting.hazel");
        }
    }
}

namespace Migration {
    public class MotionCameraProbe : Hazel.Entity {
        public bool Passed;
        void OnCreate() {
            var body = GetComponent<Hazel.Rigidbody2DComponent>();
            body.LinearVelocity = new Hazel.Vector2(2, 0);
            Translation = new Hazel.Vector3(3, 4, 0);
            var camera = FindEntityByName("Camera").GetComponent<Hazel.CameraComponent>();
            camera.OrthographicSize = 12;
            Passed = body.LinearVelocity.X == 2 && camera.OrthographicSize == 12 && camera.AspectRatio == 2;
        }
    }
}
namespace Migration {
    public class LifecycleChild : Hazel.Entity {
        public int Creates, Updates;
        public float InitialX, InitialVelocityX;
        public bool BodyReady;
        void OnCreate() { Creates++;InitialX=Translation.X;var body=GetComponent<Hazel.Rigidbody2DComponent>();InitialVelocityX=body.LinearVelocity.X;BodyReady=true; }
        void OnUpdate(float dt) { Updates++; }
        void OnDestroy() { System.Console.WriteLine("LIFECYCLE: child destroyed"); }
    }
    public class LifecycleSpawner : Hazel.Entity {
        public Hazel.Prefab Child;
        public int Updates;
        public bool InvalidatedImmediately;
        private Hazel.Entity spawned;
        void OnUpdate(float dt) {
            Updates++;
            if(Updates==1) {
                spawned=Hazel.Entity.Instantiate(Child,new Hazel.Vector3(7,3,0));
                spawned.GetComponent<Hazel.Rigidbody2DComponent>().LinearVelocity=new Hazel.Vector2(1,0);
            }
            if(Updates==2) { spawned.Destroy();spawned.Destroy();InvalidatedImmediately=!spawned.IsValid; }
            if(Updates==3) { Destroy();Destroy(); }
        }
        void OnDestroy() { System.Console.WriteLine("LIFECYCLE: spawner destroyed"); }
    }
}
namespace Migration {
    public class SpriteProbe : Hazel.Entity {
        public Hazel.Sprite Icon;
        public Hazel.SpriteAnimation Clip;
        public bool Passed, Finished;
        void OnCreate() {
            GetComponent<Hazel.SpriteRendererComponent>().SetSprite(Icon);
            var animation=GetComponent<Hazel.SpriteAnimationComponent>();
            animation.Play(Clip);animation.Pause();
            if(animation.IsPlaying)throw new System.Exception("Pause did not stop playback");
            foreach(var path in new[]{Icon.Sheet+"\0suffix","\ud800.hsprites","\udfff",new string('p',32769)}) {
                bool rejected=false;
                try{GetComponent<Hazel.SpriteRendererComponent>().SetSprite(new Hazel.Sprite(path,Icon.ID));}
                catch(System.InvalidOperationException){rejected=true;}
                if(!rejected)throw new System.Exception("Malformed sprite sheet path was accepted");
                rejected=false;
                try{animation.Play(new Hazel.SpriteAnimation(path,Clip.ID));}
                catch(System.InvalidOperationException){rejected=true;}
                if(!rejected||animation.IsPlaying)throw new System.Exception("Malformed animation path changed paused playback");
            }

            animation.Resume();if(!animation.IsPlaying)throw new System.Exception("Resume did not start playback");
            animation.Stop();if(animation.IsPlaying || animation.IsFinished)throw new System.Exception("Stop did not reset playback");
            animation.Play(Clip);Passed=true;
        }
        void OnUpdate(float timestep) {Finished=GetComponent<Hazel.SpriteAnimationComponent>().IsFinished;}
    }
}

namespace Migration {
    public class HierarchyProbe : Hazel.Entity {
        public Hazel.Entity ExpectedParent;
        public Hazel.Vector3 WorldBefore, LocalBefore, MovedWorld;
        public bool ParentMatched, MatrixMatched, QueuedGraphRetained, Detached;
        public int RequestStatus = -1, Updates;
        private Hazel.ParentingRequest request;
        void OnCreate() {
            WorldBefore = Translation; LocalBefore = LocalTranslation;
            ParentMatched = Parent != null && ExpectedParent != null && Parent.ID == ExpectedParent.ID;
            MatrixMatched = WorldMatrix.Position.X == Translation.X && WorldMatrix.Position.Y == Translation.Y;
        }
        void OnUpdate(float dt) {
            if (Updates++ == 0) {
                Translation = new Hazel.Vector3(WorldBefore.X + 1, WorldBefore.Y, WorldBefore.Z);
                MovedWorld = Translation;
                request = Detach(Hazel.ParentingMode.KeepWorld);
                QueuedGraphRetained = Parent != null && request.Status == Hazel.ParentingStatus.Pending;
            } else { Detached = Parent == null; RequestStatus = (int)request.Status; }
        }
    }
}

namespace Migration {
    public class UIActionsProbe : Hazel.Entity {
        public bool Passed;
        void OnCreate(){
            var original=Hazel.GameUI.GetBinding(Hazel.UIAction.Accept);
            var current=original;current.Key=(int)Hazel.KeyCode.V;
            Hazel.GameUI.SetBinding(Hazel.UIAction.Accept,current);
            if(Hazel.GameUI.GetBinding(Hazel.UIAction.Accept).Key!=(int)Hazel.KeyCode.V)throw new System.Exception("Managed UI rebind failed");
            bool conflict=false;try{Hazel.GameUI.SetBinding(Hazel.UIAction.Cancel,current);}catch(System.InvalidOperationException){conflict=true;}
            if(!conflict||Hazel.GameUI.GetBinding(Hazel.UIAction.Cancel).Key!=(int)Hazel.KeyCode.Escape)throw new System.Exception("Managed binding conflict changed accepted state");
            var settings=Hazel.GameUI.InputSettings;var invalid=settings;invalid.DeadZone=invalid.NeutralZone;
            bool rejected=false;try{Hazel.GameUI.InputSettings=invalid;}catch(System.InvalidOperationException){rejected=true;}
            if(!rejected||Hazel.GameUI.InputSettings.DeadZone!=settings.DeadZone)throw new System.Exception("Managed input settings validation failed");
            Hazel.GameUI.SetBinding(Hazel.UIAction.Accept,original);
            if(Hazel.GameUI.TryConsumeCancel()||FindEntityByName("Action menu").GetComponent<Hazel.UICanvasComponent>().TryConsumeCancel())throw new System.Exception("New session had stale Cancel");
            Passed=true;
        }
    }
    public class UIProbe : Hazel.Entity {
        public bool Passed;
        void OnCreate() {
            if(!FindEntityByName("UI API canvas").HasComponent<Hazel.UICanvasComponent>() || !HasComponent<Hazel.UIRectComponent>() ||
               !HasComponent<Hazel.UILayoutComponent>() || !HasComponent<Hazel.UITextStyleComponent>() ||
               !HasComponent<Hazel.UINineSliceComponent>() || !HasComponent<Hazel.UIButtonComponent>())
                throw new System.Exception("Runtime UI component reflection binding missing");
            var canvas=FindEntityByName("UI API canvas").GetComponent<Hazel.UICanvasComponent>();canvas.Visible=false;canvas.Visible=true;canvas.Enabled=false;canvas.Enabled=true;canvas.Modal=true;
            var rect=GetComponent<Hazel.UIRectComponent>();rect.Visible=false;
            if(rect.Visible||!canvas.Visible)throw new System.Exception("Rect visibility aliases Canvas");
            rect.Visible=true;rect.Enabled=false;
            if(rect.Enabled||!canvas.Enabled)throw new System.Exception("Rect enabled state aliases Canvas");
            rect.Enabled=true;canvas.Visible=false;
            if(canvas.Visible||!rect.Visible)throw new System.Exception("Canvas visibility aliases Rect");
            canvas.Visible=true;
            var button=GetComponent<Hazel.UIButtonComponent>();button.Interactable=false;button.Interactable=true;
            string action;Hazel.Entity entity;
            if(button.TryConsumeAction(out action)||Hazel.GameUI.TryConsumeAction(out entity,out action))throw new System.Exception("Fresh scene retained UI actions");
            if(Hazel.GameUI.IsPointerCaptured)throw new System.Exception("Fresh scene retained pointer capture");
            var text=GetComponent<Hazel.TextComponent>();text.Text="Managed UI";
            foreach(var invalid in new[]{"A\0B","\ud800","\udfff",new string('x',32769)}) {
                bool rejected=false;try{text.Text=invalid;}catch(System.ArgumentException){rejected=true;}
                if(!rejected||text.Text!="Managed UI")throw new System.Exception("Managed text accepted invalid UTF-16/NUL or changed last valid text");
            }
            text.Text="\ufeffManaged UI";
            if(text.Text[0]!='\ufeff')throw new System.Exception("Managed BOM text was not accepted/preserved");
            text.Text="UI é \ud83d\ude80";
            if(text.Text!="UI é \ud83d\ude80")throw new System.Exception("Supplementary text was lost");
            text.Text="Managed UI";
            text.SetFont("Fonts/Runtime.hfont",Hazel.FontStyle.BoldItalic);
            if(text.FontFamily!="Fonts/Runtime.hfont" || text.Style!=Hazel.FontStyle.BoldItalic)throw new System.Exception("Managed family/style roundtrip failed");
            foreach(var path in new[]{"../outside.hfont","Fonts/raw.ttf","C:/external.hfont","invalid\ud800.hfont"}) {
                bool rejected=false;try{text.FontFamily=path;}catch(System.ArgumentException){rejected=true;}
                if(!rejected || text.FontFamily!="Fonts/Runtime.hfont")throw new System.Exception("Invalid family selection changed accepted state");
            }
            bool invalidStyle=false;try{text.Style=(Hazel.FontStyle)99;}catch(System.ArgumentException){invalidStyle=true;}
            if(!invalidStyle || text.Style!=Hazel.FontStyle.BoldItalic)throw new System.Exception("Invalid style changed accepted state");
            text.SetFont("");
            text.SetRichText("A café label",new Hazel.TextEmphasis(2,6,Hazel.FontStyle.Bold,new Hazel.Vector4(1,.2f,.3f,.5f)));
            var spans=text.Emphasis;
            if(spans.Length!=1||spans[0].Start!=2||spans[0].End!=6||spans[0].Face!=Hazel.FontStyle.Bold||!spans[0].Color.HasValue)throw new System.Exception("Managed emphasis UTF-16/face/color roundtrip failed");
            var ink=spans[0].Color.Value;
            if(ink.X!=1||ink.Y!=.2f||ink.Z!=.3f||ink.W!=.5f)throw new System.Exception("Managed emphasis RGBA payload roundtrip failed");
            bool badSpan=false;try{text.SetRichText("e\u0301",new Hazel.TextEmphasis(0,1,Hazel.FontStyle.Italic));}catch(System.ArgumentException){badSpan=true;}
            if(!badSpan||text.Text!="A café label"||text.Emphasis.Length!=1)throw new System.Exception("Invalid emphasis partially published source/spans");
            foreach(var source in new[]{"bad\0text","\ud800","\udfff",new string('x',32769)}) {
                bool rejected=false;try{text.SetRichText(source);}catch(System.ArgumentException){rejected=true;}
                if(!rejected||text.Text!="A café label"||text.Emphasis.Length!=1)throw new System.Exception("Malformed rich replacement changed accepted source/spans");
            }
            text.Text="Managed UI";if(text.Emphasis.Length!=0)throw new System.Exception("Plain replacement retained stale emphasis");
            if(rect.LayoutVersion!=3)throw new System.Exception("Canonical UI schema mismatch");
            var overflow=GetComponent<Hazel.UITextStyleComponent>();overflow.SetOverflow(Hazel.UITextOverflow.Ellipsis,2);
            if(overflow.Overflow!=Hazel.UITextOverflow.Ellipsis || overflow.MaxLines!=2)throw new System.Exception("Managed overflow roundtrip failed");
            bool badOverflow=false;try{overflow.SetOverflow((Hazel.UITextOverflow)99,3);}catch(System.InvalidOperationException){badOverflow=true;}
            if(!badOverflow || overflow.MaxLines!=2)throw new System.Exception("Invalid overflow changed state");
            badOverflow=false;try{overflow.MaxLines=4097;}catch(System.InvalidOperationException){badOverflow=true;}
            if(!badOverflow || overflow.MaxLines!=2)throw new System.Exception("Invalid MaxLines changed state");
            overflow.MaxLines=0;overflow.Overflow=Hazel.UITextOverflow.Clip;
            var measured=FindEntityByName("Measured API target").GetComponent<Hazel.UIRectComponent>();
            measured.Width=new Hazel.UISizing(Hazel.UISizeMode.Fixed,137,20,150);
            var sizing=measured.Width;
            if(measured.LayoutVersion!=3||sizing.Mode!=Hazel.UISizeMode.Fixed||sizing.FixedSize!=137||sizing.Minimum!=20||sizing.Maximum!=150)throw new System.Exception("Measured sizing API roundtrip failed");
            bool invalidSizing=false;try{measured.Width=new Hazel.UISizing(Hazel.UISizeMode.Fixed,float.NaN,20,10);}catch(System.InvalidOperationException){invalidSizing=true;}
            if(!invalidSizing||measured.Width.FixedSize!=137)throw new System.Exception("Invalid sizing mutation changed accepted runtime state");
            var container=GetComponent<Hazel.UILayoutComponent>();
            container.SetGrid(new[]{new Hazel.UITrack(Hazel.UITrackMode.Fixed,120),new Hazel.UITrack(Hazel.UITrackMode.Fill,2,10,200)},new[]{new Hazel.UITrack(Hazel.UITrackMode.Fixed,80)},new Hazel.Vector2(4,6));
            measured.Cell=new Hazel.UIGridCell(0,1);
            if(container.Settings.Kind!=Hazel.UIContainerKind.Grid||container.Columns.Length!=2||container.Columns[1].Limit!=200||measured.Cell.Column!=1)throw new System.Exception("Managed grid ABI roundtrip failed");
            bool invalidGrid=false;try{container.SetGrid(new Hazel.UITrack[0],container.Rows,new Hazel.Vector2(0,0));}catch(System.InvalidOperationException){invalidGrid=true;}
            if(!invalidGrid||container.Columns.Length!=2)throw new System.Exception("Invalid grid mutation changed accepted state");
            container.Settings=Hazel.UILayoutSettings.Wrap(Hazel.UIAxis.Horizontal,4,9);
            if(container.Settings.LineGap!=9||container.Settings.Kind!=Hazel.UIContainerKind.Wrap)throw new System.Exception("Managed wrap settings roundtrip failed");
            measured.SetImageFit(Hazel.UIImageFit.Cover,new Hazel.Vector2(1,0));
            if(measured.ImageFit!=Hazel.UIImageFit.Cover||measured.ImageAlignment.X!=1)throw new System.Exception("Managed image fitting roundtrip failed");
            bool invalidFit=false;try{measured.SetImageFit(Hazel.UIImageFit.Contain,new Hazel.Vector2(2,0));}catch(System.InvalidOperationException){invalidFit=true;}
            if(!invalidFit||measured.ImageFit!=Hazel.UIImageFit.Cover)throw new System.Exception("Invalid managed fit changed accepted values");
            Passed=canvas.Visible&&canvas.Enabled&&canvas.Modal&&rect.Visible&&rect.Enabled&&button.Interactable;
        }
    }
}

namespace Migration {
    public class ValueOwnerProbe : Hazel.Entity {
        public bool SettersPassed,LastChecked;
        public int ToggleChanges,RadioChanges,SliderChanges,SliderCommits,SliderCancels;
        public float SliderPrevious,SliderValue;public ulong SliderGesture;
        public ulong Previous,Selected;
        void OnCreate(){
            var toggle=FindEntityByName("Value 101").GetComponent<Hazel.UIButtonComponent>();
            var group=FindEntityByName("Value 200").GetComponent<Hazel.UIRadioGroupComponent>();
            var progress=FindEntityByName("Value 300").GetComponent<Hazel.UIProgressComponent>();
            toggle.Checked=true;toggle.Checked=false;group.Selection=FindEntityByName("Value 202");group.Selection=FindEntityByName("Value 201");
            progress.Value=100;bool clamped=progress.Value==1;progress.Value=.25f;
            var slider=FindEntityByName("Value 500").GetComponent<Hazel.UISliderComponent>();slider.Value=9.5f;bool snapped=slider.Value==10;slider.Value=3;
            SettersPassed=snapped&&clamped&&!toggle.Checked&&group.Selection.ID==201&&progress.Value==.25f;
        }
        void OnUpdate(float dt){
            Hazel.UIEvent e;
            while(Hazel.GameUI.TryConsumeEvent(out e)){
                if(e.Owner==null||e.Owner.ID!=ID)throw new System.Exception("Value event owner identity");
                if(e.Kind==Hazel.UIEventKind.ToggleChanged){if(e.Source.ID!=101||e.Screen.ID!=100||e.PreviousChecked==e.Checked)throw new System.Exception("Toggle payload");++ToggleChanges;LastChecked=e.Checked;}
                else if(e.Kind==Hazel.UIEventKind.SelectionChanged){if(e.Source.ID!=200||e.Selection==null)throw new System.Exception("Radio payload");++RadioChanges;Previous=e.PreviousSelection==null?0:e.PreviousSelection.ID;Selected=e.Selection.ID;}
                else if(e.Kind==Hazel.UIEventKind.SliderChanged||e.Kind==Hazel.UIEventKind.SliderCommitted||e.Kind==Hazel.UIEventKind.SliderCancelled){
                    if(e.Source.ID!=500||e.Screen.ID!=100||e.Gesture==0||e.StartValue!=3||e.Interrupted)throw new System.Exception("Slider payload");
                    if(e.Kind==Hazel.UIEventKind.SliderChanged)++SliderChanges;else if(e.Kind==Hazel.UIEventKind.SliderCommitted)++SliderCommits;else ++SliderCancels;
                    SliderPrevious=e.PreviousValue;SliderValue=e.Value;SliderGesture=e.Gesture;
                }
                else throw new System.Exception("Value gesture generated an unrelated activation");
            }
        }
    }
}

namespace Migration {
    public class ScrollOwnerProbe : Hazel.Entity {
        public bool Ready,Revealed;public int Events;
        public Hazel.Vector2 ObservedNormalized;
        public Hazel.Vector2 ObservedOffset,ObservedRange;
        public void ReadSeparateScrollInfo() {
            var view=FindEntityByName("Scroll root").GetComponent<Hazel.UIScrollViewComponent>();
            ObservedOffset=view.Offset;ObservedRange=view.Range;
        }
        public void ReadNormalized() {
            ObservedNormalized=FindEntityByName("Scroll root").GetComponent<Hazel.UIScrollViewComponent>().Normalized;
        }
        void OnCreate(){
            var view=FindEntityByName("Scroll root").GetComponent<Hazel.UIScrollViewComponent>();
            view.Normalized=new Hazel.Vector2(0,.5f);bool half=view.Offset.Y==100&&view.Range.Y==200;
            view.Offset=new Hazel.Vector2(0,50);bool reveal=view.EnsureVisible(FindEntityByName("Scroll far"));
            Ready=half&&reveal&&view.Offset.Y==200;view.Offset=new Hazel.Vector2(0,0);
        }
        void OnUpdate(float dt){Hazel.UIEvent e;while(Hazel.GameUI.TryConsumeEvent(out e)){
            ++Events;if(e.Action=="reveal")Revealed=FindEntityByName("Scroll root").GetComponent<Hazel.UIScrollViewComponent>().EnsureVisible(FindEntityByName("Scroll far"),true);
        }}
    }
}

namespace Migration {
    public class UIFlagFailureProbe : Hazel.Entity {
        public int Property;
        public bool Rejected;
        public void ChangeFlag() {
            Rejected=false;
            try {
                var canvas=FindEntityByName("Atomic canvas").GetComponent<Hazel.UICanvasComponent>();
                var control=FindEntityByName("Atomic button");
                switch(Property) {
                    case 0: canvas.Visible=false;break;
                    case 1: canvas.Enabled=false;break;
                    case 2: canvas.Modal=true;break;
                    case 3: control.GetComponent<Hazel.UIButtonComponent>().Interactable=false;break;
                    case 4: control.GetComponent<Hazel.UIRectComponent>().Visible=false;break;
                    case 5: control.GetComponent<Hazel.UIRectComponent>().Enabled=false;break;
                    default: throw new Exception("Unknown flag probe");
                }
            } catch(InvalidOperationException) { Rejected=true; }
        }
    }
    public class RecoveryTargetProbe : Hazel.Entity {
        private static RecoveryTargetProbe retired;
        private static string clipToRemove;
        private static int creates,destroys;
        private static bool bodyReady,cleanupRejected;
        public static void Configure(string clip) { clipToRemove=clip; }
        void OnCreate() {
            retired=this;++creates;
            bodyReady=GetComponent<Hazel.Rigidbody2DComponent>()!=null;
            GetComponent<Hazel.Rigidbody2DComponent>().LinearVelocity=new Hazel.Vector2(1,0);
            Hazel.SaveData.Write("target-side-effect","accepted before native startup failure");
            Hazel.Game.AudioVolume=.75f;
            Hazel.Game.Exit();
            Hazel.Scene.LoadScene("Scenes/RecoveryTrap.hazel");
            // Remove only the test-owned dependency, after target loading has
            // accepted it and before the next entity starts its native audio.
            System.IO.File.Delete(clipToRemove);
        }
        void OnDestroy() {
            ++destroys;
            Hazel.Scene.LoadScene("Scenes/RecoveryTrap.hazel");
            try { Hazel.Game.Exit(); } catch(InvalidOperationException) { cleanupRejected=true; }
        }
        public static int Report() {
            return creates+10*destroys+(bodyReady?100:0)+(cleanupRejected?1000:0)+
                   (retired!=null&&!retired.IsValid?10000:0);
        }
    }
}

namespace Migration {
    public class DropdownOwnerProbe : Hazel.Entity {
        public bool Ready;public int Events;public ulong Selected,Previous;
        void OnCreate(){var d=FindEntityByName("Dropdown").GetComponent<Hazel.UIDropdownComponent>();Ready=d.Selection.ID==311;d.Selection=FindEntityByName("Dropdown first option");Ready=Ready&&d.Selection.ID==300;d.Selection=FindEntityByName("Dropdown last option");}
        void OnUpdate(float dt){Hazel.UIEvent e;while(Hazel.GameUI.TryConsumeEvent(out e)){if(e.Kind!=Hazel.UIEventKind.SelectionChanged||e.Source.ID!=200||e.Screen.ID!=100||e.Owner.ID!=ID)throw new System.Exception("Dropdown event identity/kind mismatch");++Events;Previous=e.PreviousSelection.ID;Selected=e.Selection.ID;}}
    }
}

namespace Migration {
    public class CompositionOwnerProbe : Hazel.Entity {
        public bool Ready;public int Events;public ulong Requested,Selected;
        Hazel.UITabsComponent tabs;Hazel.Entity settings,journal;
        void OnCreate(){tabs=FindEntityByName("Tabs fixture").GetComponent<Hazel.UITabsComponent>();settings=FindEntityByName("Settings tab");journal=FindEntityByName("Journal tab");Ready=tabs.Selection.ID==210&&settings.GetComponent<Hazel.UITabComponent>().Page.ID==220&&FindEntityByName("Journal action").GetComponent<Hazel.UITooltipComponent>().Body.ID==241;}
        void OnUpdate(float dt){
            if(Requested!=0){tabs.Selection=Requested==210?settings:journal;Requested=0;}
            Hazel.UIEvent e;while(Hazel.GameUI.TryConsumeEvent(out e)){if(e.Kind!=Hazel.UIEventKind.SelectionChanged||e.Source.ID!=200||e.Screen.ID!=100||e.Owner.ID!=ID)throw new System.Exception("Composition owner envelope");++Events;Selected=e.Selection.ID;}
        }
    }
}
namespace Migration {
    public class TextEntryOwnerProbe : Hazel.Entity {
        public bool Ready,Replace,Owned;public int Changes,Commits,Cancels;public string LastText,Before;
        Hazel.UITextEntryComponent field;
        void OnCreate(){field=FindEntityByName("Name field").GetComponent<Hazel.UITextEntryComponent>();Ready=field.Text=="a\u0301";}
        void OnUpdate(float dt){
            Owned=Hazel.GameUI.IsTextInputOwned;
            if(Replace){field.Text="Programmatic é";Replace=false;}
            Hazel.UIEvent e;while(Hazel.GameUI.TryConsumeEvent(out e)){
                if(e.Owner==null||e.Owner.ID!=ID||e.Source.ID!=500)throw new System.Exception("Text owner envelope");
                Before=e.PreviousText;LastText=e.Text;
                if(e.Kind==Hazel.UIEventKind.TextChanged)++Changes;
                else if(e.Kind==Hazel.UIEventKind.TextCommitted)++Commits;
                else if(e.Kind==Hazel.UIEventKind.TextCancelled)++Cancels;
                else throw new System.Exception("Duplicate/non-text field event");
            }
        }
    }
}
namespace Migration {
    public class StyleOwnerProbe : Hazel.Entity {
        public bool Ready,Changed;
        void OnCreate(){var e=FindEntityByName("Name field");var appearance=e.GetComponent<Hazel.UIAppearanceComponent>();var value=e.GetComponent<Hazel.UITextEntryComponent>().Text;appearance.Style=new Hazel.UIStyleSelection("","Field");appearance.ResetOverrides(Hazel.UIStyleGroups.Foreground);appearance.UseLocalOverrides(Hazel.UIStyleGroups.Background);if(appearance.Overrides!=Hazel.UIStyleGroups.Background)throw new System.Exception("Typed override presence");appearance.ResetOverrides(Hazel.UIStyleGroups.Background);Ready=appearance.Style.Enabled&&appearance.Style.Variant=="Field"&&e.GetComponent<Hazel.UITextEntryComponent>().Text==value;}
        void OnUpdate(float dt){if(Changed)return;var e=FindEntityByName("Name field");var appearance=e.GetComponent<Hazel.UIAppearanceComponent>();appearance.Style=new Hazel.UIStyleSelection("","Control");Changed=appearance.Style.Asset==""&&appearance.Style.Variant=="Control";Hazel.UIEvent value;if(Hazel.GameUI.TryConsumeEvent(out value))throw new System.Exception("Appearance assignment fabricated a control event");}
    }
}

namespace Migration {
    public class ManagedStringProbe : Hazel.Entity {
        public bool Passed, LoadValid;
        public Hazel.Prefab SnapshotPrefab;
        public Hazel.Sprite SnapshotSprite;
        public Hazel.SpriteAnimation SnapshotClip;
        const string Payload = "Café Ελληνικά \ud83d\ude80";
        const string PrefabPath = "Prefabs/café \ud83d\ude80.hprefab";
        const string ScenePath = "Scenes/café \ud83d\ude80.hazel";

        static void Reject(System.Action action) {
            bool rejected = false;
            try { action(); } catch (System.InvalidOperationException) { rejected = true; }
            if (!rejected) throw new System.Exception("Malformed managed input was accepted");
        }
        void OnUpdate(float dt) {
            if (LoadValid) { LoadValid = false; Hazel.Scene.LoadScene(ScenePath); return; }
            if (Passed) return;
            Hazel.SaveData.Write("journey", Payload);
            if (Hazel.SaveData.Read("journey") != Payload) throw new System.Exception("Unicode save roundtrip");
            foreach (var slot in new[] {"journey\0other", "café", "journey\ud800", "\udfff", new string('s', 97), null, ""}) {
                Reject(() => Hazel.SaveData.Write(slot, "replacement"));
                Reject(() => Hazel.SaveData.Read(slot));
                if (Hazel.SaveData.Read("journey") != Payload) throw new System.Exception("Rejected slot changed valid prefix");
            }
            foreach (var payload in new[] {Payload + "\0tail", "\ud800", "\udfff", "\ud800x", new string('x', 65537), new string('é', 32769), null, ""}) {
                Reject(() => Hazel.SaveData.Write("journey", payload));
                if (Hazel.SaveData.Read("journey") != Payload) throw new System.Exception("Rejected replacement changed accepted save");
            }
            var boundary = new string('é', 32766) + "🚀"; // Exactly 65536 UTF-8 bytes, not UTF-16 units.
            Hazel.SaveData.Write("boundary", boundary);
            Reject(() => Hazel.SaveData.Write("boundary", boundary + "x"));
            if (Hazel.SaveData.Read("boundary") != boundary) throw new System.Exception("Payload byte limit changed accepted contents");

            int count = Children.Length;
            var child = Hazel.Entity.Instantiate(new Hazel.Prefab(PrefabPath), Hazel.Vector3.Zero);
            if (child == null || !child.IsValid || Children.Length != count)
                throw new System.Exception("Valid supplementary prefab path failed");
            child.Destroy();
            foreach (var path in new[] {PrefabPath + "\0suffix", "\ud800.hprefab", "\udfff", new string('p', 32769)}) {
                Reject(() => Hazel.Entity.Instantiate(new Hazel.Prefab(path), Hazel.Vector3.Zero));
                if (Children.Length != count) throw new System.Exception("Malformed prefab partially mutated hierarchy");
            }
            foreach (var path in new[] {ScenePath + "\0suffix", "Scenes/Target.hazel\0suffix", "\ud800.hazel", "\udfff", new string('p', 32769)})
                Hazel.Scene.LoadScene(path); // Existing API logs rejection; native harness checks no request commits.
            foreach (var path in new string[] {null, ""}) {
                bool rejected = false;
                try { Hazel.Scene.LoadScene(path); } catch (System.ArgumentException) { rejected = true; }
                if (!rejected) throw new System.Exception("Empty scene-path contract changed");
            }
            if (FindEntityByName("café \ud83d\ude80") == null) throw new System.Exception("Unicode entity identifier was lost");
            bool badName = false;
            try { FindEntityByName("café \ud83d\ude80\0suffix"); } catch (System.ArgumentException) { badName = true; }
            if (!badName) throw new System.Exception("Entity name was truncated");
            Passed = true;
        }
        public void PoisonPrefab() { SnapshotPrefab = new Hazel.Prefab(PrefabPath + "\0suffix"); }
        public void PoisonSprite() { SnapshotSprite = new Hazel.Sprite("sheet\ud800.hsprites", 1); }
        public void PoisonClip() { SnapshotClip = new Hazel.SpriteAnimation("sheet\0suffix", 1); }
        public void ClearSnapshot() { SnapshotPrefab = null; SnapshotSprite = null; SnapshotClip = null; }
    }
}

namespace Migration {
    // A string survives a collectible reload without rooting a type in the old assembly.
    public class FaultSibling : Hazel.Entity {
        const string Key = "Migration.ScriptInitialization";
        internal static string Mode => (string)AppContext.GetData(Key);
        static string trace = "";
        internal static void Record(string item) {
            trace += item;
            Console.WriteLine("SCRIPT TRACE " + trace);
        }
        public static void Configure(string mode) { AppContext.SetData(Key, mode); trace = ""; }
        public static int Matches(string expected) => trace == expected ? 1 : 0;
        bool spawned;
        void OnCreate() { Record("S"); }
        void OnUpdate(float dt) {
            if (spawned) return;
            spawned = true;
            Record("U");
            if (Mode != "initial" && Mode != "reload") {
                Hazel.Entity.Instantiate(new Hazel.Prefab("Prefabs/Fault.hprefab"), Hazel.Vector3.Zero);
                Record("P");
            }
        }
        void OnDestroy() { Record("D"); }
    }
    public class FaultChild : Hazel.Entity {
        public FaultChild() {
            FaultSibling.Record("C");
            if (FaultSibling.Mode is "initial" or "deferred" or "reload")
                throw new InvalidOperationException("fixture constructor rejected");
        }
        void OnCreate() {
            FaultSibling.Record("I");
            if (FaultSibling.Mode == "create") throw new InvalidOperationException("fixture OnCreate rejected");
        }
        void OnUpdate(float dt) { FaultSibling.Record("U"); Destroy(); Destroy(); }
        void OnDestroy() { FaultSibling.Record("X"); }
    }
}

namespace Migration {
    public class SaveStart : Hazel.Entity {
        void OnCreate() {
            string value = Hazel.SaveData.Read("score");
            if (value != "" && value != "2") throw new InvalidOperationException("Unexpected launch score");
            string expected = Hazel.SaveData.IsPersistent ? "default" : "";
            foreach (var slot in new[] { "engine-ui-bindings", "Engine-UI-Bindings" }) {
                bool refused = false;
                try { Hazel.SaveData.Write(slot, "takeover"); }
                catch (InvalidOperationException error) {
                    refused = error.Message.Contains(slot) && error.Message.Contains("choose another slot");
                }
                if (!refused || Hazel.SaveData.Read("engine-ui-bindings") != expected ||
                    Hazel.SaveData.Read("score") != value)
                    throw new InvalidOperationException("Missing recovery diagnostic or progress changed");
            }
            Hazel.SaveData.Write("score", value == "" ? "1" : "3");
            var binding = Hazel.GameUI.GetBinding(Hazel.UIAction.Accept);
            if (binding.Key != (int)Hazel.KeyCode.Enter) throw new InvalidOperationException("Expected defaults");
            binding.Key = (int)Hazel.KeyCode.V;
            Hazel.GameUI.SetBinding(Hazel.UIAction.Accept, binding);
            Hazel.Scene.LoadScene("Scenes/Next.hazel");
        }
    }
    public class SaveNext : Hazel.Entity {
        public bool Passed;
        void OnCreate() {
            var value = Hazel.SaveData.Read("score");
            if ((value != "1" && value != "3") ||
                Hazel.GameUI.GetBinding(Hazel.UIAction.Accept).Key != (int)Hazel.KeyCode.V)
                throw new InvalidOperationException("Scene transition lost progress or controls");
            Hazel.GameUI.ResetBindings();
            if (Hazel.GameUI.GetBinding(Hazel.UIAction.Accept).Key != (int)Hazel.KeyCode.Enter)
                throw new InvalidOperationException("Reset failed");
            Hazel.SaveData.Write("score", value == "1" ? "2" : "4");
            Passed = true;
        }
    }
    public class LegacyReadProbe : Hazel.Entity {
        public bool Passed;
        void OnCreate() {
            const string slot = "engine-ui-bindings";
            try { Hazel.SaveData.Read(slot); }
            catch (InvalidOperationException error) {
                if (!error.Message.Contains(slot) || !error.Message.Contains("Preserve the file")) throw;
                try { Hazel.SaveData.Write(slot, "reset"); }
                catch (InvalidOperationException refused) {
                    Passed = refused.Message.Contains("choose another slot");
                }
            }
        }
    }
    public class SaveFailedStart : Hazel.Entity {
        void OnCreate() { throw new InvalidOperationException("Intentional save fixture startup failure"); }
    }
}
